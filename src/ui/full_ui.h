#ifndef FREEHDS_UI_FEATURES_H
#define FREEHDS_UI_FEATURES_H
// Host previews and tests exercise the full UI that fits with SPI0 fonts.
#if defined(EXTERNAL_FONTS) || !defined(__arm__)
#define FREEHDS_FULL_UI 1
#endif
#endif
