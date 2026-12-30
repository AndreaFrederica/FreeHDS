#ifndef FREEHDS_UI_FEATURES_H
#define FREEHDS_UI_FEATURES_H
// Host previews and tests exercise the full UI that fits with SPI0 fonts.
#if defined(EXTERNAL_FONTS) || !defined(__arm__)
#define FREEHDS_FULL_UI 1
#ifndef FREEHDS_NO_RECORD
#define FREEHDS_HAS_RECORD 1
#endif
#ifndef FREEHDS_NO_KEYPAD
#define FREEHDS_HAS_KEYPAD 1
#endif
#endif
#endif
