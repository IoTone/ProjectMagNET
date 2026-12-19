/*
 * face.h: what the two panels show in normal running.
 *
 * External (320x240): the Platform face of the UI brief §4.1: a segment
 * clock, the state rail, an observed row (観) and a forecast row (予).
 * Internal (240x135): the Now page, §5: seconds clock, the reading with its
 * station and age, attribution.
 *
 * This first version is drawn in C. The brief's plan is for the layout to
 * move into the Forth bundle (FSD §9.2) over the drawing words; the segment
 * digits and badges here become those words.
 */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void face_start(void);
void face_invalidate(void);
void face_register_words(void);   /* mode.  face-mode!  idle!  panel-refresh */     /* redraw everything on the next pass */
#ifdef __cplusplus
}
#endif
