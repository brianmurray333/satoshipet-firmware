#ifndef TEXT_SCROLL_H
#define TEXT_SCROLL_H

// A block of text taller than its box scrolls up by itself and starts over
// (the job cards' titles). No hardware calls, so it's tested on a computer
// (test/shop_fit_test.py).
//
// extraPx: how much taller the text is than its box (0: it fits, no scroll);
// t: ms since the text showed. Holds at the top, glides up a line's height
// every TEXT_SCROLL_LINE_MS, holds at the end, then jumps back to the top.
static const unsigned long TEXT_SCROLL_HOLD_MS = 1600;
static const unsigned long TEXT_SCROLL_LINE_MS = 700;

inline int textScrollOffset(int extraPx, int linePx, unsigned long t) {
  if (extraPx <= 0 || linePx <= 0) return 0;
  unsigned long glide = (unsigned long)extraPx * TEXT_SCROLL_LINE_MS / linePx;
  unsigned long cycle = TEXT_SCROLL_HOLD_MS + glide + TEXT_SCROLL_HOLD_MS;
  unsigned long c = t % cycle;
  if (c < TEXT_SCROLL_HOLD_MS) return 0;
  if (c >= TEXT_SCROLL_HOLD_MS + glide) return extraPx;
  return (int)((c - TEXT_SCROLL_HOLD_MS) * linePx / TEXT_SCROLL_LINE_MS);
}

#endif
