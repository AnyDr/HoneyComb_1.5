#pragma once

/* Selectable catalogue availability; neither flag grants power or TX.
 * White Light and Rainbow Wave are permanent baseline effects. */
#ifndef HC_ENABLE_DIAG_PROGRESSIVE_FILL
#define HC_ENABLE_DIAG_PROGRESSIVE_FILL 0
#endif

#if HC_ENABLE_DIAG_PROGRESSIVE_FILL != 0 && HC_ENABLE_DIAG_PROGRESSIVE_FILL != 1
#error "HC_ENABLE_DIAG_PROGRESSIVE_FILL must be 0 or 1"
#endif

#ifndef HC_ENABLE_NIGHT_SKY
#define HC_ENABLE_NIGHT_SKY 1
#endif

#if HC_ENABLE_NIGHT_SKY != 0 && HC_ENABLE_NIGHT_SKY != 1
#error "HC_ENABLE_NIGHT_SKY must be 0 or 1"
#endif

#ifndef HC_ENABLE_FLAME
#define HC_ENABLE_FLAME 1
#endif

#if HC_ENABLE_FLAME != 0 && HC_ENABLE_FLAME != 1
#error "HC_ENABLE_FLAME must be 0 or 1"
#endif

#ifndef HC_ENABLE_RED_ALERT
#define HC_ENABLE_RED_ALERT 1
#endif

#if HC_ENABLE_RED_ALERT != 0 && HC_ENABLE_RED_ALERT != 1
#error "HC_ENABLE_RED_ALERT must be 0 or 1"
#endif

#ifndef HC_ENABLE_THREE_BODIES
#define HC_ENABLE_THREE_BODIES 1
#endif

#if HC_ENABLE_THREE_BODIES != 0 && HC_ENABLE_THREE_BODIES != 1
#error "HC_ENABLE_THREE_BODIES must be 0 or 1"
#endif

#ifndef HC_ENABLE_WATERFALL
#define HC_ENABLE_WATERFALL 1
#endif

#if HC_ENABLE_WATERFALL != 0 && HC_ENABLE_WATERFALL != 1
#error "HC_ENABLE_WATERFALL must be 0 or 1"
#endif

#ifndef HC_ENABLE_LAVA_LAMP
#define HC_ENABLE_LAVA_LAMP 1
#endif

#if HC_ENABLE_LAVA_LAMP != 0 && HC_ENABLE_LAVA_LAMP != 1
#error "HC_ENABLE_LAVA_LAMP must be 0 or 1"
#endif

#ifndef HC_ENABLE_CHAOS
#define HC_ENABLE_CHAOS 1
#endif

#if HC_ENABLE_CHAOS != 0 && HC_ENABLE_CHAOS != 1
#error "HC_ENABLE_CHAOS must be 0 or 1"
#endif

#ifndef HC_ENABLE_AURORA
#define HC_ENABLE_AURORA 1
#endif

#if HC_ENABLE_AURORA != 0 && HC_ENABLE_AURORA != 1
#error "HC_ENABLE_AURORA must be 0 or 1"
#endif

#ifndef HC_ENABLE_RIPPLE
#define HC_ENABLE_RIPPLE 1
#endif

#if HC_ENABLE_RIPPLE != 0 && HC_ENABLE_RIPPLE != 1
#error "HC_ENABLE_RIPPLE must be 0 or 1"
#endif

#ifndef HC_ENABLE_ECLIPSE
#define HC_ENABLE_ECLIPSE 0
#endif

#if HC_ENABLE_ECLIPSE != 0 && HC_ENABLE_ECLIPSE != 1
#error "HC_ENABLE_ECLIPSE must be 0 or 1"
#endif

#ifndef HC_ENABLE_HEX_PULSE
#define HC_ENABLE_HEX_PULSE 1
#endif

#if HC_ENABLE_HEX_PULSE != 0 && HC_ENABLE_HEX_PULSE != 1
#error "HC_ENABLE_HEX_PULSE must be 0 or 1"
#endif

#ifndef HC_ENABLE_METEOR
#define HC_ENABLE_METEOR 1
#endif

#if HC_ENABLE_METEOR != 0 && HC_ENABLE_METEOR != 1
#error "HC_ENABLE_METEOR must be 0 or 1"
#endif

#ifndef HC_ENABLE_MATRIX
#define HC_ENABLE_MATRIX 1
#endif

#if HC_ENABLE_MATRIX != 0 && HC_ENABLE_MATRIX != 1
#error "HC_ENABLE_MATRIX must be 0 or 1"
#endif

#ifndef HC_ENABLE_FIRE_SIMULATION
#define HC_ENABLE_FIRE_SIMULATION 1
#endif

#if HC_ENABLE_FIRE_SIMULATION != 0 && HC_ENABLE_FIRE_SIMULATION != 1
#error "HC_ENABLE_FIRE_SIMULATION must be 0 or 1"
#endif

#ifndef HC_ENABLE_SNOW_FALL
#define HC_ENABLE_SNOW_FALL 1
#endif

#if HC_ENABLE_SNOW_FALL != 0 && HC_ENABLE_SNOW_FALL != 1
#error "HC_ENABLE_SNOW_FALL must be 0 or 1"
#endif

#ifndef HC_ENABLE_CONFETTI
#define HC_ENABLE_CONFETTI 1
#endif

#if HC_ENABLE_CONFETTI != 0 && HC_ENABLE_CONFETTI != 1
#error "HC_ENABLE_CONFETTI must be 0 or 1"
#endif

#ifndef HC_ENABLE_HEXAGONAL_WAVES
#define HC_ENABLE_HEXAGONAL_WAVES 1
#endif

#if HC_ENABLE_HEXAGONAL_WAVES != 0 && HC_ENABLE_HEXAGONAL_WAVES != 1
#error "HC_ENABLE_HEXAGONAL_WAVES must be 0 or 1"
#endif

#ifndef HC_ENABLE_GLITTER_RAINBOW
#define HC_ENABLE_GLITTER_RAINBOW 1
#endif

#if HC_ENABLE_GLITTER_RAINBOW != 0 && HC_ENABLE_GLITTER_RAINBOW != 1
#error "HC_ENABLE_GLITTER_RAINBOW must be 0 or 1"
#endif
