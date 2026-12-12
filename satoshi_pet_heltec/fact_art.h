#ifndef FACT_ART_H
#define FACT_ART_H

#include <Arduino.h>
#include "HT_SSD1306Wire.h"

// The animations for the Bitcoin facts screen (fact_art.cpp)
enum FactArt : uint8_t {
  ART_COIN, ART_GLOBE, ART_SATOSHI, ART_PAPER, ART_BLOCKS, ART_JAR, ART_PICKAXE,
  ART_NETWORK, ART_PLANE, ART_WALLET, ART_PIZZA, ART_SPLIT, ART_CLOCK, ART_BULB
};

// The animation for fact `factIndex` of bitcoin_facts[]
uint8_t factArtFor(int factIndex);
// Draws animation `kind` at time t (ms) in the 40 x 40 box at (bx, by)
void drawFactArt(SSD1306Wire &display, uint8_t kind, int bx, int by, unsigned long t);

#endif
