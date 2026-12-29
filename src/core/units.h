/*
 * Units and scale factors, kept apart (see issue #1):
 *
 * - X_PER_Y converts a quantity in Y into X (100 * PS_PER_NS is 100 ns in ps).
 * - E3, E6 are the scale of fixed-point quantities named *_eN, which hold the
 *   value times 10^N in the base unit their name gives (integ_ppt_e6: ppt,
 *   in steps of 1e-6 ppt). They are never used to convert a unit.
 *
 * The constants are plain int where they fit, so that 32-bit arithmetic stays
 * 32-bit; 64-bit expressions get their width from their operands.
 */
#ifndef UNITS_H
#define UNITS_H

#define UV_PER_MV 1000
#define PS_PER_NS 1000
#define PS_PER_US 1000000
#define PS_PER_MS 1000000000
#define MS_PER_S 1000
#define PPT_PER_PPB 1000

#define E3 1000
#define E6 1000000LL

#endif
