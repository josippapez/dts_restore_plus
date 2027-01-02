/* SPDX-License-Identifier: LGPL-2.1-or-later
 * felshvc -- Dolby Vision profile 7 as one scalable HEVC (SHVC) stream, so that
 * the TV's decoder adds the full enhancement layer (FEL) itself.
 *
 * Per film frame the decoder gets the 1080p enhancement picture as layer 0 and
 * the 4K main picture as layer 1, not shown. Then, once all earlier film frames are
 * out, it gets a picture made here that is main * w0 + scaled enhancement * w1 +
 * offset, shown, with a profile 8.1 RPU. Coded picture data is copied untouched, only headers are
 * written anew.
 *
 * Use:
 *   push one access unit at a time, then pull until there is nothing left. The
 *   input is copied, so its buffer can go as soon as push returns. There is no
 *   global state; one instance belongs to one stream and one thread at a time.
 *   After a seek: flush, then push from any place. Output starts at the next
 *   keyframe that both layers share.
 *   At the end of the stream: drain, then pull the rest.
 *
 * Before the film:
 *   40 units with grey pictures that are never shown come first, after a flush as
 *   well. One of these stays in LG's decoder for the whole film: when that decoder is
 *   flushed, it can lose track of who has its first picture buffer, and then a film
 *   picture in there turns up again with green lines. After every 4000 film frames 10
 *   more units put another one in its place. All have the time of the film frame that
 *   follows.
 *
 * When the output starts:
 *   the first unit comes out once both layers have a keyframe of the same film
 *   frame and everything in them is supported, so a caller can wait for it
 *   before it sets its caps and lets the decoder open. In a single-track file
 *   that takes the keyframe, the pictures shown before it but sent after it, and
 *   one more access unit. From then on a push returns the film frames that both
 *   layers have now; only keyframes that may have such leading pictures wait for
 *   the pushes behind them. Units come out in coding order; what is shown in them is
 *   in display order, so the decoder has nothing to reorder.
 *
 * The main video alone:
 *   a decoder that has started on two layers can't go back to one. So once a unit
 *   has come out, a single-track film goes on in two-layer form even where the
 *   enhancement layer or its RPU is missing, damaged or can't be used, and takes
 *   the enhancement layer in again at its next keyframe. The same after a flush, if
 *   the main video has a keyframe and the enhancement layer has none with it. A plain
 *   copy of each main picture is shown then, so that all shown pictures come in the
 *   order in which they are shown. The RPU is the film's own as profile 8.1.
 *   FelShvcUnit.fel and felshvc_reason () tell. Keep the instance over a flush: it
 *   has to remember that the decoder is in two-layer mode.
 *   With the layers in two tracks there is no such mode.
 *
 * What the output is:
 *   Annex B, one access unit with all its layers per FelShvcUnit, to be passed on
 *   in one buffer each (caps: stream-format=byte-stream, alignment=au, and no
 *   codec_data). The parameter sets are in the stream, all of them again at every
 *   keyframe of the main video, and must stay there. The picture is always
 *   FELSHVC_WIDTH x FELSHVC_HEIGHT, 10 bit 4:2:0; as metadata it is profile 8.1.
 *   There are 2 or 3 units per film frame, and one of them is shown. The
 *   decoder must be in two-layer mode: shvc-layer=el together with
 *   dolby-vision-layer=bl.
 *
 * When a push doesn't return FELSHVC_OK, the units made before it are good and
 * can still be pulled, and every further push returns the same result.
 *   Before the first unit has come out: play the film without this library.
 *   Later it can only be the main video itself, or two separate tracks.
 *   FELSHVC_BAD_DATA: pull, flush and go on pushing. The film continues at the
 *     next keyframe. If the decoder isn't flushed as well, send it an
 *     end-of-sequence NAL unit for both layers first (type 36, layers 0 and 1).
 *   FELSHVC_UNSUPPORTED, FELSHVC_NO_MEMORY: this stream can't go on, and a flush
 *     doesn't change that. Drain and pull, so that the decoder shows its last
 *     pictures.
 */
#ifndef FELSHVC_H
#define FELSHVC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FELSHVC_WIDTH 3840
#define FELSHVC_HEIGHT 2160

typedef struct FelShvc FelShvc;

typedef enum {
  FELSHVC_OK,
  FELSHVC_BAD_DATA,
  FELSHVC_UNSUPPORTED,
  FELSHVC_NO_MEMORY,
} FelShvcResult;

/* The input tracks; also the layer numbers in the new stream. */
typedef enum {
  FELSHVC_EL,
  FELSHVC_BL,
} FelShvcLayer;

typedef struct {
  uint8_t *data;                  /* one access unit, Annex B; release it with free () */
  size_t size;
  int64_t pts;                    /* negative if unknown */
  bool key;                       /* decoding can start here: the first unit, and the last after a drain */
  bool fel;                       /* its film frame gets the enhancement layer */
  unsigned picture_buffer_demand; /* new decoder, 4K film picture: held + made + two on screen; 0 otherwise.
                                     Realtek: with those of layer 0, two in one buffer */
} FelShvcUnit;

/* length_size: bytes of the length in front of each NAL unit (1 to 4), 0 for
 * Annex B. NULL without memory. */
FelShvc *felshvc_new (int length_size);
void felshvc_free (FelShvc * s);

/* The film's frame rate for the parameter sets, such as 24000, 1001: the TV sets
 * its screen up by it, whatever rate the caps have. Call it before the first push;
 * without it the new stream has no rate. */
void felshvc_set_rate (FelShvc * s, uint32_t num, uint32_t denom);

/* Picture buffers for the 4K layer in LG's decoder, which it finds in a second SPS for
 * that layer. Without it there is no such SPS and the decoder has 9. The grey picture
 * has one of them all the time. 10 is the most: the hardware knows 19 pictures of both
 * layers together, and the small one takes up to 9, after a few skips also in a film
 * that needs only 6. One more ruins the picture until the film is started again. It is
 * enough: at most 6 main pictures, the grey one, one being made and two on the screen.
 * Before the first push. */
void felshvc_set_buffers (FelShvc * s, int buffers);

/* webOS 26, and the G4 and G5 on webOS 25, have another decoder. It refuses pictures with as many references as ours at the
 * film's own level, shows the small layer wherever the 4K picture is hidden, and finds its
 * number of buffers in other places; felshvc_set_buffers () only has to be more than 0.
 * Before the first push. */
void felshvc_set_webos26 (FelShvc * s, bool webos26);

/* Realtek's decoder (B4 to B6). One B4 has played it, and froze. All of this was read in the
 * firmware. It takes the form of webOS 26, with these differences:
 *   - The RPU belongs to layer 1. With the number of layer 0 behind a picture of layer 1, as
 *     LG's own decoder wants it, it would be ignored.
 *   - It doesn't look at pic_output_flag. What hides our main pictures is their number, which
 *     is below that of the made picture shown last. So the first one after a start or a seek is
 *     shown, at the time of its film frame: it gets the RPU too, and no grey picture goes first.
 *     A flush of the decoder forgets the last number in layer 0 only, so here the numbers go on
 *     after a seek.
 *   - Both layers share its picture buffers, but it allows each layer as many as if it was
 *     alone. Once none is left it waits for one forever. buffers is how many the film may need,
 *     see picture_buffer_demand. Before a film picture would need more, the enhancement layer
 *     goes, and doesn't come back: felshvc_fits () is false then, and felshvc_reason () has the
 *     numbers.
 * Before the first push. */
void felshvc_set_realtek (FelShvc * s, int buffers);
bool felshvc_fits (const FelShvc * s);

/* Full-frame Dolby Vision: the active area in the metadata (level 5) becomes the full
 * frame, so that the TV darkens nothing. Before the first push. */
void felshvc_set_full_area (FelShvc * s, bool full_area);

/* One access unit of a track and its time in nanoseconds, negative if unknown.
 * A single-track file is all FELSHVC_BL: the enhancement layer is in there as NAL
 * type 63, the RPU as type 62. Parameter sets that are only in the container can
 * be pushed on their own first, as NAL units. */
FelShvcResult felshvc_push (FelShvc * s, FelShvcLayer track,
    const uint8_t * data, size_t size, int64_t pts);
bool felshvc_pull (FelShvc * s, FelShvcUnit * unit);

/* Forget all pictures (seek). */
void felshvc_flush (FelShvc * s);

/* End of the stream: queues what is left and one keyframe that isn't shown,
 * without which the decoder keeps the last pictures. Flush before the next push. */
FelShvcResult felshvc_drain (FelShvc * s);

/* Why the last push or drain didn't return FELSHVC_OK, or why the film goes on
 * without the enhancement layer; empty if neither. */
const char *felshvc_reason (const FelShvc * s);

#endif
