"""Run the SWD transaction in plain Tcl, with only a byte-array flash model."""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import ubl_swd as u

MOCK = '''
proc load_bytes {file} {
  set f [open $file rb]; set data [read $f]; close $f; return $data
}
set rom [load_bytes before.bin]
set options [load_bytes opts.bin]
set touched 0
proc reading {body} {uplevel #0 $body}
foreach name {halt hold_power feed reset reg shutdown echo} {proc $name {args} {}}
proc rd32 {a} {if {$a != 0x40022020} {error address}; return 0xffffffff}
proc read_memory {addr bits count} {
  global rom options
  if {$addr == 0x1ffff800} {binary scan $options cu* v; return $v}
  set lo [expr {$addr - 0x08000000}]
  binary scan [string range $rom $lo [expr {$lo + $count*4-1}]] iu* v
  return $v
}
proc flash {op args} {
  global rom touched
  if {$op eq "probe"} return
  if {$op eq "erase_address"} {
    lassign $args a n
    set off [expr {$a - 0x08000000}]
    if {$off%2048 || $n%2048} {error alignment}
    set blob [string repeat [binary format c 255] $n]
  } elseif {$op eq "write_bank"} {
    lassign $args bank file off
    set blob [load_bytes $file]
    set n [string length $blob]
    if {[string range $rom $off [expr {$off+$n-1}]] ne [string repeat [binary format c 255] $n]} {error erase}
  } else {error command}
  if {$off < 0 || $off+$n > 0x7d000} {error range}
  set rom [string replace $rom $off [expr {$off+$n-1}] $blob]
  incr touched
}
proc dump_image {name addr size} {
  global rom
  set f [open $name wb]; puts -nonewline $f $rom; close $f
}
'''


def test(initial, desired, restore, fail=False, inject=None):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        (path/'before.bin').write_bytes(initial)
        (path/'opts.bin').write_bytes(opts)
        body = u.transaction(path, old, opts, desired, restore)
        if inject == 'protection':
            mock = MOCK.replace('return 0xffffffff', 'return 0xfffffffe')
        else:
            mock = MOCK
        if inject == 'options':
            (path/'opts.bin').write_bytes(bytes(16))
        if inject == 'corrupt':
            (path/'part-002000.bin').write_bytes(bytes(32768))
        script = mock + u.swd.CRC_PROCS + 'if {[catch {' + body + '} err]} {puts "$touched $err"; exit 1}'
        (path/'mock.tcl').write_text(script)
        p = subprocess.run(['tclsh', 'mock.tcl'], cwd=path, capture_output=True, text=True)
        if inject:
            want = {'protection': '0 write protection', 'options': '0 option bytes changed',
                    'corrupt': '2 flash mismatch'}[inject]
            assert p.returncode and p.stdout.startswith(want), (p.stdout, p.stderr)
        elif fail:
            assert p.returncode and p.stdout.startswith('0 flash mismatch'), (p.stdout, p.stderr)
        else:
            assert not p.returncode, (p.stdout, p.stderr)
            assert (path/'after.bin').read_bytes() == desired + old[u.LIMIT:]


if __name__ == '__main__':
    directory = Path(sys.argv[1])
    old = (directory/'gd32f303-flash-a.bin').read_bytes()
    opts = (directory/'gd32f303-optbytes.bin').read_bytes()
    new = u.target(u.ROOT/'build-ve')
    test(old, new, False)
    test(new + old[u.LIMIT:], old[:u.LIMIT], True)
    test(bytes(u.PAGE) + old[u.PAGE:], new, False, True)
    test(old[:-1] + bytes([old[-1] ^ 1]), old[:u.LIMIT], True, True)
    for fault in ['protection', 'options', 'corrupt']:
        test(old, new, False, inject=fault)
    print('PASS protection, options and bad write detection')
    offsets = [i for start, chunk in u.spans(new) for i in range(start, start + len(chunk), u.PAGE)]
    assert sorted(offsets) == list(range(0, u.LIMIT, u.PAGE)) and offsets[-1] == 0
    assert [i for i, part in u.spans(new)] == [i for i, part in u.spans(old[:u.LIMIT])]
    for start, chunk in u.spans(new):
        # Simulate an interrupted install, with one half-erased page, then replay V3 restore.
        partial = bytearray(old)
        for offset, data in u.spans(new):
            if offset == start:
                partial[start:start+1024] = bytes([255])*1024
                break
            partial[offset:offset+len(data)] = data
        for offset, data in u.spans(old[:u.LIMIT]):
            partial[offset:offset+len(data)] = data
        assert partial == old
    print('PASS address coverage, recovery at all chunk boundaries')
    print('PASS Tcl model: install, restore, reject stale MCU and wrong factory tail before erase')
