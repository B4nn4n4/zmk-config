#pragma once
#include <dt-bindings/zmk/keys.h>

/*
 * Shared alpha definitions for QWERTY.
 * Geometries differ (Hatsu 52 vs Zen 42 vs Tractyl 30+thumbs) so we
 * expose per-row letter macros, not full bindings vectors.
 *
 * QWERTY:
 *   Q W E R T | Y U I O P
 *   A S D F G | H J K L SEMI
 *   Z X C V B | N M CMMA DOT FSLH
 *
 * Individual keycode macros (no &kp prefix) — allows wrapping with
 * &bhm for homerow mods: &bhm LSHIFT QW_R2L1 etc.
 */

/* ── QWERTY letters ── */
#define QW_R1L1 Q
#define QW_R1L2 W
#define QW_R1L3 E
#define QW_R1L4 R
#define QW_R1L5 T
#define QW_R1R1 Y
#define QW_R1R2 U
#define QW_R1R3 I
#define QW_R1R4 O
#define QW_R1R5 P

#define QW_R2L1 A
#define QW_R2L2 S
#define QW_R2L3 D
#define QW_R2L4 F
#define QW_R2L5 G
#define QW_R2R1 H
#define QW_R2R2 J
#define QW_R2R3 K
#define QW_R2R4 L
#define QW_R2R5 SEMI

#define QW_R3L1 Z
#define QW_R3L2 X
#define QW_R3L3 C
#define QW_R3L4 V
#define QW_R3L5 B
#define QW_R3R1 N
#define QW_R3R2 M
#define QW_R3R3 CMMA
#define QW_R3R4 DOT
#define QW_R3R5 FSLH
