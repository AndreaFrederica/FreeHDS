"""FreeHDS desktop panel. Starts offline. USB is opened only from Connect."""
import io
import time
from collections import deque
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, ttk
from types import SimpleNamespace

import numpy as np
from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg, NavigationToolbar2Tk
from matplotlib.figure import Figure
from PIL import Image, ImageTk

import hds25s
import oscm
import scope_analysis as analysis


class Panel:
    def __init__(self, root):
        self.root = root
        self.scope = None
        self.record = None
        self.table = None
        self.page = None
        self.meter_rows = deque(maxlen=3600)
        self.meter_timer = None
        self.status = tk.StringVar(value="离线")
        self.source = tk.StringVar()
        root.title("FreeHDS")
        root.geometry("1100x720")
        root.protocol("WM_DELETE_WINDOW", self.close)
        root.report_callback_exception = self.error
        bar = ttk.Frame(root, padding=8)
        bar.pack(fill="x")
        self.connect = ttk.Button(bar, text="连接 USB", command=self.toggle)
        self.connect.pack(side="left")
        self.buttons(bar, [("打开记录", self.open), ("模拟信号", self.demo), ("导出 CSV", self.export)])
        ttk.Label(bar, textvariable=self.status).pack(side="right", padx=6)
        self.tabs = ttk.Notebook(root)
        self.tabs.pack(fill="both", expand=True, padx=10, pady=6)
        self.plot = ttk.Frame(self.tabs)
        self.remote = ttk.Frame(self.tabs)
        self.packets = ttk.Frame(self.tabs)
        for page, label in ((self.plot, "波形与频谱"), (self.remote, "远程面板"), (self.packets, "协议解码")):
            self.tabs.add(page, text=label)
        actions = ttk.Frame(self.plot, padding=6)
        actions.pack(fill="x")
        self.buttons(actions, [("保存停机记录", self.capture), ("读取机内分析", self.snapshot),
                               ("时域", self.time), ("FFT", self.fft), ("XY", self.xy)])
        ttk.Label(actions, textvariable=self.source).pack(side="right")
        self.stats = tk.Text(self.plot, width=32, font=("Consolas", 10), padx=10, pady=10, relief="flat")
        self.stats.pack(side="right", fill="y")
        self.figure = Figure(figsize=(7, 5), tight_layout=True)
        self.canvas = FigureCanvasTkAgg(self.figure, master=self.plot)
        NavigationToolbar2Tk(self.canvas, self.plot)
        self.canvas.get_tk_widget().pack(fill="both", expand=True)
        self.screen = ttk.Label(self.remote, text="连接后按刷新读取屏幕")
        self.screen.pack(side="left", expand=True)
        keys = ttk.Frame(self.remote, padding=12)
        keys.pack(side="right")
        labels = ("F1", "F2", "F3", "F4", "Mode", "CH1/2", "HOR", "Back", "System", "Save", "↑", "↓", "←", "→",
                  "Measure", "Auto", "Trig", "Run/Stop")
        for i, label in enumerate(labels):
            button = ttk.Button(keys, text=label, command=lambda key=i+1: self.press(key))
            button.grid(row=i//3, column=i%3, padx=3, pady=6, ipady=6)
        ttk.Button(keys, text="刷新", command=self.refresh).grid(row=6, columnspan=3, sticky="ew")
        packet_bar = ttk.Frame(self.packets, padding=6)
        packet_bar.pack(fill="x")
        self.buttons(packet_bar, [("读取解码", self.decode)])
        self.tree = ttk.Treeview(self.packets, columns=oscm.PACKET_HEADER, show="headings")
        for name in oscm.PACKET_HEADER:
            self.tree.heading(name, text=name)
            self.tree.column(name, width=max(85, len(name)*9), stretch=False)
        horizontal = ttk.Scrollbar(self.packets, orient="horizontal", command=self.tree.xview)
        horizontal.pack(side="bottom", fill="x")
        self.tree.configure(xscrollcommand=horizontal.set)
        scroll = ttk.Scrollbar(self.packets, command=self.tree.yview)
        scroll.pack(side="right", fill="y")
        self.tree.configure(yscrollcommand=scroll.set)
        self.tree.pack(fill="both", expand=True)
        self.meter = ttk.Frame(self.tabs)
        self.tabs.add(self.meter, text="万用表")
        meter_bar = ttk.Frame(self.meter, padding=8)
        meter_bar.pack(fill="x")
        self.buttons(meter_bar, [("开始读取", self.start_meter), ("停止", self.stop_meter)])
        self.reading = tk.StringVar(value="在设备上选择万用表功能或打开电压叠加")
        ttk.Label(meter_bar, textvariable=self.reading, font=("Consolas", 15)).pack(side="right")
        self.meter_plot = Figure(figsize=(8, 5), tight_layout=True)
        self.meter_canvas = FigureCanvasTkAgg(self.meter_plot, master=self.meter)
        self.meter_canvas.get_tk_widget().pack(fill="both", expand=True)
        self.demo()

    def start_meter(self):
        self.device()
        self.stop_meter()
        self.meter_rows.clear()
        self.meter_start = time.monotonic()
        self.poll_meter()

    def stop_meter(self):
        if self.meter_timer is not None:
            self.root.after_cancel(self.meter_timer)
            self.meter_timer = None

    def poll_meter(self):
        self.meter_timer = None
        scope = self.device()
        data = scope.dmm_result()
        names = ("DCV", "ACV", "RES", "CONT", "DIOD", "CAP", "DCA", "ACA", "DCmV", "ACmV", "DCmA", "ACmA",
                 "Unknown", "Unknown", "LOOP")
        func = names[data["function"]]
        value = data["value"] if not data["health"] else float("nan")
        if np.isfinite(data["freq_hz"]) and not data["health"]:
            func, value = "FREQ", data["freq_hz"]
        if not self.meter_rows or self.meter_rows[-1][1:3] != (func, data["seq"]):
            self.meter_rows.append((time.monotonic() - self.meter_start, func, data["seq"], value,
                                    data["health"], data["range"], data["auto"], data["hold"], data["rel"]))
            self.meter_plot.clear()
            ax = self.meter_plot.subplots()
            recent = []
            for row in reversed(self.meter_rows):
                if row[1] != func:
                    break
                recent.append(row)
            recent.reverse()
            ax.plot([row[0] for row in recent], [row[3] for row in recent], ".-", color="#086ba8")
            ax.set_xlabel("s")
            ax.set_ylabel(func + " (SI)")
            ax.grid(alpha=.22)
            self.meter_canvas.draw_idle()
        state = {1: "NO DATA", 6: "OL", 7: "STALE"}.get(data["health"], f"{value:.7g}")
        flags = " ".join(key.upper() for key in ("auto", "hold", "rel") if data[key] == 1)
        self.reading.set(f"{func}  {state}  {flags}")
        self.meter_timer = self.root.after(250, self.poll_meter)

    @staticmethod
    def buttons(bar, actions):
        for label, action in actions:
            ttk.Button(bar, text=label, command=action).pack(side="left", padx=3)

    def error(self, kind, error, traceback):
        self.status.set(str(error)[:90])

    def close(self):
        self.stop_meter()
        if self.scope:
            self.scope.close()
        self.root.destroy()

    def device(self):
        if not self.scope:
            raise ValueError("请先连接 USB")
        return self.scope

    def toggle(self):
        self.stop_meter()
        if self.scope:
            self.scope.close()
            self.scope = None
            self.connect.config(text="连接 USB")
            self.status.set("离线")
            self.screen.config(image="", text="未连接")
            return
        scope = hds25s.HDS25S(clock=False)
        try:
            name = scope.idn()
            if not hds25s.is_open_idn(name):
                raise ValueError("需要 FreeHDS 固件")
        except Exception:
            scope.close()
            raise
        self.scope = scope
        self.connect.config(text="断开 USB")
        self.status.set(name)

    def refresh(self):
        try:
            data = oscm.read_screen_png(self.device())
        except SystemExit as error:
            raise ValueError(str(error)) from None
        image = Image.open(io.BytesIO(data)).resize((640, 480), Image.Resampling.NEAREST)
        self.photo = ImageTk.PhotoImage(image)
        self.screen.config(image=self.photo, text="")

    def press(self, key):
        self.device().write(f":KEY {key}")
        self.root.after(300, self.refresh)

    def demo(self):
        times = np.arange(-4000, 4000) * 1e-7
        phase = 2 * np.pi * 10000 * times
        self.record = times, 1e-7, {"ch1": np.sin(phase), "ch2": .5 * np.sin(phase - np.pi/4)}
        self.source.set("模拟信号 · 10 kHz")
        self.time()

    def open(self, path=None):
        path = path or filedialog.askopenfilename(filetypes=[("FreeHDS", "*.npz")])
        if path:
            self.record = analysis.load_archive(path)
            self.source.set(Path(path).name)
            self.time()

    def capture(self):
        scope = self.device()
        path = filedialog.asksaveasfilename(defaultextension=".npz", confirmoverwrite=False)
        if path:
            analysis.capture(scope, SimpleNamespace(out=Path(path)))
            self.open(path)

    def decode(self):
        packet = oscm.packet_snapshot(self.device())
        if not packet:
            raise ValueError("当前无稳定解码，请停止采集后重试")
        self.page = packet[1]
        self.tree.delete(*self.tree.get_children())
        for row in self.page:
            self.tree.insert("", "end", values=row)

    def export(self):
        tab = self.tabs.index("current")
        if tab == 3 and not self.meter_rows:
            raise ValueError("请先读取万用表")
        if tab == 1 or (tab == 2 and self.page is None):
            raise ValueError("请先选择波形或读取解码")
        path = filedialog.asksaveasfilename(defaultextension=".csv", confirmoverwrite=False)
        if path:
            if tab == 3:
                names = ["elapsed_s", "function", "sequence", "value_si", "health", "range", "auto", "hold", "relative"]
                rows = self.meter_rows
            else:
                names, rows = self.table if tab == 0 else (oscm.PACKET_HEADER, self.page)
            analysis.save_csv(Path(path), names, rows)
            self.status.set(f"已保存 {Path(path).name}")

    def show(self, names, rows, stats, bode=False):
        self.tabs.select(self.plot)
        self.table = names, rows
        self.figure.clear()
        ax = self.figure.subplots()
        ax.grid(alpha=.22)
        ax.set_xlabel(names[0])
        for i, label in enumerate(names[1:], 1):
            if label.endswith("_min") and label.startswith(("M1_", "M2_")):
                colour = "#7732ad" if label.startswith("M1_") else "#008963"
                ax.fill_between(rows[:, 0], rows[:, i], rows[:, i + 1], color=colour, alpha=.26)
                ax.plot(rows[:, 0], rows[:, i:i+2], color=colour, linewidth=.85, label=[label[:2], "_nolegend_"])
                continue
            if label in ("M1_max", "M2_max"):
                continue
            axis = ax.twinx() if bode and i == 2 else ax
            axis.plot(rows[:, 0], rows[:, i], color=("#a85b00", "#086ba8")[i-1], label=label, linewidth=1.1)
            if bode:
                axis.set_xscale("log")
                axis.set_ylabel(label)
        if not bode:
            ax.legend(loc="upper right")
        self.canvas.draw_idle()
        self.stats.configure(state="normal")
        self.stats.delete("1.0", "end")
        for name, fields in stats.items():
            self.stats.insert("end", name + "\n")
            for key, value in fields.items():
                self.stats.insert("end", f"{key:16s} {value:.6g}\n")
            self.stats.insert("end", "\n")
        self.stats.configure(state="disabled")

    def snapshot(self):
        data = self.device().query_ieee("ANAL:DATA?")
        names, rows, stats = analysis.analysis_table(data)
        self.source.set("机内分析")
        self.record = None
        self.show(names, rows, {data[:4].decode(): stats}, data.startswith(b"BODE"))

    def waveform(self):
        if not self.record:
            raise ValueError("请先打开或采集波形记录")
        return self.record

    def time(self):
        times, dt, traces = self.waveform()
        self.show(["time_s", *(ch+"_v" for ch in traces)], np.column_stack([times, *traces.values()]),
                  analysis.metrics(times, dt, traces))

    def fft(self):
        hz, spectra = analysis.fft(*self.waveform())
        stats = {key: {"peak_hz": hz[np.argmax(v)], "peak_v": v.max()} for key, v in spectra.items()}
        self.show(["frequency_hz", *spectra], np.column_stack([hz, *spectra.values()]), stats)

    def xy(self):
        _, _, traces = self.waveform()
        if len(traces) != 2:
            raise ValueError("XY 需要双通道记录")
        self.show(["ch1_v", "ch2_v"], np.column_stack([traces["ch1"], traces["ch2"]]), {})


if __name__ == "__main__":
    window = tk.Tk()
    Panel(window)
    window.mainloop()
