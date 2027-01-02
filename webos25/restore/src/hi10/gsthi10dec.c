/* SPDX-License-Identifier: LGPL-2.1-or-later
 * gsthi10dec.c -- 10-bit H.264 (Hi10P) on TVs whose video chip only takes 8 bit.
 *
 * LG's decoder firmware refuses such a film at its first parameter set ("bitDepth != 0"), and the
 * H.264 part of the chip has no 10-bit mode. So hi10dec decodes it on the processor with FFmpeg
 * and hands LG's own video sink plain 8-bit pictures, dithered, the way LG's MJPEG decoder
 * (lxmjpegdec) does. Sync, pause, seeking, subtitles and picture settings stay LG's.
 *
 * The caps of the sink pad name the bit depth, so every other stream goes to LG's decoder as
 * without this plugin.
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <dlfcn.h>
#include <string.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <gst/video/gstvideodecoder.h>

#include <libavcodec/avcodec.h>
#include <libavutil/pixdesc.h>

#include "hi10pic.h"

GST_DEBUG_CATEGORY_STATIC (hi10dec_debug);
#define GST_CAT_DEFAULT (hi10dec_debug)

/* ------------------------------------------------------------------- LG's side */

/* What lxvideosink reads from each buffer, from the debug info of LG's libgstlxbase.so.0.9.0 on
 * webOS 25. Older and newer webOS have other fields in it: see lx_layout_is_ours (). */
typedef struct
{
  guint32 hma_paddr;
  gpointer hma_vaddr;
  gint32 width, height;
  gint32 container_width, container_height;
  gint32 subsample_hor, subsample_ver;
  gint32 fr_num, fr_den;
  gint32 container_fr_num, container_fr_den;
  guint32 dts_gap_avg;
  guint32 addr_y, stride_y;
  guint32 addr_c, stride_c;
  guint32 decoder_priv;         /* 0: a plain picture, not one of the chip's */
  gint32 crop_left, crop_right, crop_top, crop_bottom;
  gint32 interlace;
  guint32 par_w, par_h;
  gint32 actual_width, actual_height;
  guint8 transfer_characteristics, color_primaries, matrix_coeffs, unused;
  gint32 video_full_range_flag;
  guint8 hdr_sei[0x20];
  guint32 brief_afd;
  guint32 hdr_type;
  GList *extra;
  void (*free_func) (gpointer priv, GstBuffer * buffer);
  gpointer buffer_priv;
  GstMiniObjectDisposeFunction origin_dispose;
  gpointer element;
  gpointer vdec;
  gboolean write_flag;
} LXDEBuffer;

/* The addresses are 32 bit, so this is only right on 32-bit ARM. */
G_STATIC_ASSERT (sizeof (LXDEBuffer) == 0xb8);
G_STATIC_ASSERT (G_STRUCT_OFFSET (LXDEBuffer, decoder_priv) == 0x44);
G_STATIC_ASSERT (G_STRUCT_OFFSET (LXDEBuffer, hdr_type) == 0x98);

#define LX_POOL "photofb"       /* the memory lxmjpegdec uses */
#define LX_ALIGN 0x8000         /* of a picture and of its colour half, as there */
#define LX_PICTURES 6

static struct
{
  guint32 (*hma_alloc) (const char *pool, int size, int align, void **vaddr);
  void (*hma_free) (guint32 paddr);
  GstBuffer *(*buffer_new) (GstObject * owner, gsize size);
  void (*buffer_set_priv) (GstObject * owner, GstBuffer * buffer);
  void (*buffer_set_dec_priv) (GstObject * owner, gpointer vdec, GstBuffer * buffer);
} lx;

/* LG's own function writes three fields behind the ones that differ between the versions.
 * Where they land tells which version this TV has. */
static gboolean
lx_layout_is_ours (void)
{
  static guint8 owner, vdec;    /* only their addresses are used */
  GstBuffer *buffer = gst_buffer_new_allocate (NULL, 0x200, NULL);
  GstMiniObjectDisposeFunction dispose = GST_MINI_OBJECT_CAST (buffer)->dispose;
  LXDEBuffer found;

  gst_buffer_memset (buffer, 0, 0, 0x200);
  lx.buffer_set_dec_priv ((GstObject *) & owner, &vdec, buffer);
  GST_MINI_OBJECT_CAST (buffer)->dispose = dispose;
  gst_buffer_extract (buffer, 0, &found, sizeof found);
  gst_buffer_unref (buffer);
  return found.origin_dispose == dispose && found.element == &owner && found.vdec == &vdec;
}

static gboolean
lx_open (void)
{
  /* libgstlxbase uses libhma without naming it, so libhma goes first and for everybody. */
  void *hma = dlopen ("libhma.so.2", RTLD_NOW | RTLD_GLOBAL);
  void *base = dlopen ("libgstlxbase.so.0", RTLD_NOW | RTLD_LOCAL);

  if (base == NULL || hma == NULL)
    return FALSE;
  *(void **) &lx.hma_alloc = dlsym (hma, "libhma_alloc");
  *(void **) &lx.hma_free = dlsym (hma, "libhma_free");
  *(void **) &lx.buffer_new = dlsym (base, "gst_lx_buffer_new_and_alloc");
  *(void **) &lx.buffer_set_priv = dlsym (base, "gst_lx_buffer_set_priv");
  *(void **) &lx.buffer_set_dec_priv = dlsym (base, "gst_lx_buffer_set_dec_priv");
  return lx.hma_alloc && lx.hma_free && lx.buffer_new && lx.buffer_set_priv
      && lx.buffer_set_dec_priv && lx_layout_is_ours ();
}

/* ---------------------------------------------------- pictures shared with the screen */

typedef struct _Pool Pool;
typedef struct
{
  Pool *pool;
  guint32 paddr;
  guint8 *vaddr;
  gboolean busy;                /* the sink or the screen has it */
} Picture;

/* The pictures of one size. After a change of size the old ones are still on the screen, so a
 * pool lives until its last picture is back. */
struct _Pool
{
  gint refs;                    /* the element and every busy picture */
  GMutex lock;
  GCond back;
  gboolean flushing;
  gsize stride, chroma_at;
  Picture pictures[LX_PICTURES];
};

static void
pool_unref (Pool * pool)
{
  if (!g_atomic_int_dec_and_test (&pool->refs))
    return;
  for (guint i = 0; i < LX_PICTURES; i++)
    if (pool->pictures[i].paddr != 0)
      lx.hma_free (pool->pictures[i].paddr);
  g_mutex_clear (&pool->lock);
  g_cond_clear (&pool->back);
  g_free (pool);
}

static Pool *
pool_new (gint width, gint height)
{
  Pool *pool = g_new0 (Pool, 1);
  gsize size;

  pool->refs = 1;
  g_mutex_init (&pool->lock);
  g_cond_init (&pool->back);
  pool->stride = GST_ROUND_UP_16 (width);
  size = pool->stride * GST_ROUND_UP_16 (height);
  pool->chroma_at = GST_ROUND_UP_N (size, LX_ALIGN);
  size = pool->chroma_at + GST_ROUND_UP_N (size / 2, LX_ALIGN);
  for (guint i = 0; i < LX_PICTURES; i++) {
    Picture *picture = &pool->pictures[i];
    void *vaddr = NULL;

    picture->pool = pool;
    picture->paddr = lx.hma_alloc (LX_POOL, size, LX_ALIGN, &vaddr);
    picture->vaddr = vaddr;
    if (picture->paddr == 0 || vaddr == NULL) {
      pool_unref (pool);
      return NULL;
    }
  }
  return pool;
}

/* Waits for the screen to give one back. NULL on a flush. */
static Picture *
pool_take (Pool * pool)
{
  Picture *picture = NULL;

  g_mutex_lock (&pool->lock);
  while (!pool->flushing) {
    for (guint i = 0; i < LX_PICTURES && picture == NULL; i++)
      if (!pool->pictures[i].busy)
        picture = &pool->pictures[i];
    if (picture != NULL) {
      picture->busy = TRUE;
      g_atomic_int_inc (&pool->refs);
      break;
    }
    g_cond_wait (&pool->back, &pool->lock);
  }
  g_mutex_unlock (&pool->lock);
  return picture;
}

static void
pool_set_flushing (Pool * pool, gboolean flushing)
{
  g_mutex_lock (&pool->lock);
  pool->flushing = flushing;
  g_cond_broadcast (&pool->back);
  g_mutex_unlock (&pool->lock);
}

/* LG's buffer calls it when the last one who had it lets go. */
static void
picture_is_back (gpointer priv, GstBuffer * buffer)
{
  Picture *picture = priv;
  Pool *pool = picture->pool;

  g_mutex_lock (&pool->lock);
  picture->busy = FALSE;
  g_cond_broadcast (&pool->back);
  g_mutex_unlock (&pool->lock);
  pool_unref (pool);
}

/* ------------------------------------------------------------------------ element */

#define GST_TYPE_HI10DEC (gst_hi10dec_get_type ())
G_DECLARE_FINAL_TYPE (GstHi10Dec, gst_hi10dec, GST, HI10DEC, GstVideoDecoder)

struct _GstHi10Dec
{
  GstVideoDecoder parent;

  AVCodecContext *codec;
  AVPacket *packet;
  AVFrame *frame;
  GstVideoCodecState *input_state;

  GMutex pool_lock;             /* pool and flushing: a flush comes from another thread */
  Pool *pool;
  gboolean flushing;
  gint width, height;           /* of the pictures in pool */
};

G_DEFINE_TYPE (GstHi10Dec, gst_hi10dec, GST_TYPE_VIDEO_DECODER);

static GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-h264, "
        "stream-format = (string) { avc, avc3, byte-stream }, alignment = (string) au, "
        "profile = (string) { high-10, high-10-intra, progressive-high-10 }, "
        "chroma-format = (string) \"4:2:0\", "
        "bit-depth-luma = (uint) { 9, 10 }, bit-depth-chroma = (uint) { 9, 10 }, "
        "width = (int) [ 16, 1920 ], height = (int) [ 16, 1088 ]"));

static GstStaticPadTemplate src_template = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-raw, format = (string) I420, "
        "width = (int) [ 16, 1920 ], height = (int) [ 16, 1088 ], "
        "framerate = (fraction) [ 0/1, 2147483647/1 ]"));

/* All cores but one, which is for the rest of the player. The TV switches cores off while it has
 * little to do, so this asks for all there are. On a C5 three threads were faster than four, and
 * each takes about 10 MB. */
static gint
hi10dec_threads (void)
{
  gchar *text = NULL;
  gint last = 0;

  if (g_file_get_contents ("/sys/devices/system/cpu/possible", &text, NULL, NULL)) {
    const gchar *dash = strrchr (text, '-');

    last = dash ? atoi (dash + 1) : 0;
  }
  g_free (text);
  return CLAMP (last, 1, 3);
}

static void
hi10dec_drop_pool (GstHi10Dec * self)
{
  Pool *pool;

  g_mutex_lock (&self->pool_lock);
  pool = self->pool;
  self->pool = NULL;
  g_mutex_unlock (&self->pool_lock);
  if (pool != NULL)
    pool_unref (pool);
}

static void
hi10dec_set_flushing (GstHi10Dec * self, gboolean flushing)
{
  g_mutex_lock (&self->pool_lock);
  self->flushing = flushing;
  if (self->pool != NULL)
    pool_set_flushing (self->pool, flushing);
  g_mutex_unlock (&self->pool_lock);
}

/* Called for the first picture and whenever its size changes. */
static GstFlowReturn
hi10dec_new_size (GstHi10Dec * self)
{
  GstVideoDecoder *decoder = GST_VIDEO_DECODER (self);
  gint width = self->frame->width, height = self->frame->height;
  GstVideoCodecState *state;
  Pool *pool;

  hi10dec_drop_pool (self);
  if (width > 1920 || height > 1088) {
    GST_ELEMENT_ERROR (self, STREAM, WRONG_TYPE, (NULL), ("%dx%d is too large", width, height));
    return GST_FLOW_ERROR;
  }
  if ((pool = pool_new (width, height)) == NULL) {
    GST_ELEMENT_ERROR (self, RESOURCE, NO_SPACE_LEFT, (NULL),
        ("no memory for %d pictures of %dx%d", LX_PICTURES, width, height));
    return GST_FLOW_ERROR;
  }
  g_mutex_lock (&self->pool_lock);
  pool->flushing = self->flushing;
  self->pool = pool;
  g_mutex_unlock (&self->pool_lock);
  self->width = width;
  self->height = height;

  state = gst_video_decoder_set_output_state (decoder, GST_VIDEO_FORMAT_I420, width, height,
      self->input_state);
  state->caps = gst_video_info_to_caps (&state->info);
  gst_caps_set_simple (state->caps, "video-mime-type", G_TYPE_STRING, "video/x-h264", NULL);
  GST_INFO_OBJECT (self, "%" GST_PTR_FORMAT, state->caps);
  gst_video_codec_state_unref (state);
  return gst_video_decoder_negotiate (decoder) ? GST_FLOW_OK : GST_FLOW_NOT_NEGOTIATED;
}

static GstBuffer *
hi10dec_make_buffer (GstHi10Dec * self, Picture * picture, const GstVideoInfo * info)
{
  const AVFrame *frame = self->frame;
  const Pool *pool = picture->pool;
  GstBuffer *buffer = lx.buffer_new (GST_OBJECT (self), sizeof (LXDEBuffer));
  LXDEBuffer de = { 0, };

  de.width = de.container_width = de.actual_width = frame->width;
  de.height = de.container_height = de.actual_height = frame->height;
  de.subsample_hor = de.subsample_ver = 2;
  de.container_fr_num = GST_VIDEO_INFO_FPS_N (info);
  de.container_fr_den = GST_VIDEO_INFO_FPS_D (info);
  de.addr_y = picture->paddr;
  de.addr_c = picture->paddr + pool->chroma_at;
  de.stride_y = de.stride_c = pool->stride;
  de.par_w = GST_VIDEO_INFO_PAR_N (info);
  de.par_h = GST_VIDEO_INFO_PAR_D (info);
  /* The film's own colours as in its header, 0xff where it doesn't say. */
  de.transfer_characteristics =
      frame->color_trc == AVCOL_TRC_UNSPECIFIED ? 0xff : frame->color_trc;
  de.color_primaries = frame->color_primaries == AVCOL_PRI_UNSPECIFIED ? 0xff : frame->color_primaries;
  de.matrix_coeffs = frame->colorspace == AVCOL_SPC_UNSPECIFIED ? 0xff : frame->colorspace;
  de.unused = 0xff;
  de.video_full_range_flag = frame->color_range == AVCOL_RANGE_UNSPECIFIED ? -1
      : frame->color_range == AVCOL_RANGE_JPEG;
  memset (de.hdr_sei, 0xff, sizeof de.hdr_sei);
  de.free_func = picture_is_back;
  de.buffer_priv = picture;
  gst_buffer_fill (buffer, 0, &de, sizeof de);
  lx.buffer_set_priv (GST_OBJECT (self), buffer);
  return buffer;
}

/* Frames FFmpeg will never show: what follows a jump into the middle of a group, or damaged
 * ones. The base class would keep them. */
static void
hi10dec_release_older (GstHi10Dec * self, guint32 shown)
{
  GstVideoDecoder *decoder = GST_VIDEO_DECODER (self);
  GList *frames = gst_video_decoder_get_frames (decoder);

  for (GList * l = frames; l != NULL; l = l->next) {
    GstVideoCodecFrame *frame = l->data;

    /* No picture is shown more than 16 places away from where it is in the file. */
    if (frame->system_frame_number + 16 < shown)
      gst_video_decoder_release_frame (decoder, gst_video_codec_frame_ref (frame));
  }
  g_list_free_full (frames, (GDestroyNotify) gst_video_codec_frame_unref);
}

static GstFlowReturn
hi10dec_show (GstHi10Dec * self)
{
  GstVideoDecoder *decoder = GST_VIDEO_DECODER (self);
  AVFrame *picture = self->frame;
  const AVPixFmtDescriptor *format = av_pix_fmt_desc_get (picture->format);
  guint32 number = GPOINTER_TO_UINT (picture->opaque);
  GstVideoCodecFrame *frame;
  GstVideoCodecState *state;
  GstFlowReturn ret;
  Picture *out;

  if (format == NULL || format->comp[0].depth < 9 || format->comp[0].depth > 10
      || format->log2_chroma_w != 1 || format->log2_chroma_h != 1) {
    GST_ELEMENT_ERROR (self, STREAM, WRONG_TYPE, (NULL),
        ("%s is not 10-bit 4:2:0", format ? format->name : "the stream"));
    return GST_FLOW_ERROR;
  }
  if ((frame = gst_video_decoder_get_frame (decoder, number)) == NULL)
    return GST_FLOW_OK;
  if ((self->pool == NULL || picture->width != self->width || picture->height != self->height)
      && (ret = hi10dec_new_size (self)) != GST_FLOW_OK) {
    gst_video_codec_frame_unref (frame);
    return ret;
  }
  if ((out = pool_take (self->pool)) == NULL) {
    gst_video_codec_frame_unref (frame);
    return GST_FLOW_FLUSHING;
  }
  hi10_to_nv12 (out->vaddr, out->vaddr + out->pool->chroma_at, out->pool->stride,
      (const guint8 * const *) picture->data, picture->linesize,
      picture->width, picture->height, format->comp[0].depth);

  state = gst_video_decoder_get_output_state (decoder);
  frame->output_buffer = hi10dec_make_buffer (self, out, &state->info);
  gst_video_codec_state_unref (state);
  hi10dec_release_older (self, number);
  return gst_video_decoder_finish_frame (decoder, frame);
}

/* Shows what is finished. AVERROR (EAGAIN) in *more when it wants more input. */
static GstFlowReturn
hi10dec_receive (GstHi10Dec * self, int *more)
{
  GstFlowReturn ret = GST_FLOW_OK;

  while (ret == GST_FLOW_OK && (*more = avcodec_receive_frame (self->codec, self->frame)) >= 0) {
    ret = hi10dec_show (self);
    av_frame_unref (self->frame);
  }
  if (ret == GST_FLOW_OK && *more != AVERROR (EAGAIN) && *more != AVERROR_EOF)
    GST_VIDEO_DECODER_ERROR (self, 1, STREAM, DECODE, (NULL), ("FFmpeg: %s", av_err2str (*more)), ret);
  return ret;
}

static GstFlowReturn
gst_hi10dec_finish (GstVideoDecoder * decoder)
{
  GstHi10Dec *self = GST_HI10DEC (decoder);
  GstFlowReturn ret;
  int more = 0;

  if (self->codec == NULL)
    return GST_FLOW_OK;
  avcodec_send_packet (self->codec, NULL);
  do
    ret = hi10dec_receive (self, &more);
  while (ret == GST_FLOW_OK && more != AVERROR_EOF);
  avcodec_flush_buffers (self->codec);
  return ret;
}

static gboolean
gst_hi10dec_flush (GstVideoDecoder * decoder)
{
  GstHi10Dec *self = GST_HI10DEC (decoder);

  if (self->codec != NULL)
    avcodec_flush_buffers (self->codec);
  return TRUE;
}

static GstFlowReturn
gst_hi10dec_handle_frame (GstVideoDecoder * decoder, GstVideoCodecFrame * frame)
{
  GstHi10Dec *self = GST_HI10DEC (decoder);
  GstFlowReturn ret = GST_FLOW_OK;
  GstMapInfo map;
  int sent, more;

  if (!gst_buffer_map (frame->input_buffer, &map, GST_MAP_READ)) {
    gst_video_codec_frame_unref (frame);
    return GST_FLOW_ERROR;
  }
  self->packet->data = map.data;        /* avcodec_send_packet () copies it */
  self->packet->size = map.size;
  self->packet->opaque = GUINT_TO_POINTER (frame->system_frame_number);
  self->packet->flags = GST_VIDEO_CODEC_FRAME_IS_SYNC_POINT (frame) ? AV_PKT_FLAG_KEY : 0;
  while ((sent = avcodec_send_packet (self->codec, self->packet)) == AVERROR (EAGAIN)
      && (ret = hi10dec_receive (self, &more)) == GST_FLOW_OK);
  self->packet->data = NULL;
  self->packet->size = 0;
  gst_buffer_unmap (frame->input_buffer, &map);

  if (sent < 0 && ret == GST_FLOW_OK) {
    GST_VIDEO_DECODER_ERROR (self, 1, STREAM, DECODE, (NULL), ("FFmpeg: %s", av_err2str (sent)), ret);
    gst_video_decoder_release_frame (decoder, frame);
    return ret;
  }
  gst_video_codec_frame_unref (frame);
  return ret == GST_FLOW_OK ? hi10dec_receive (self, &more) : ret;
}

static void
hi10dec_close (GstHi10Dec * self)
{
  avcodec_free_context (&self->codec);
  g_clear_pointer (&self->input_state, gst_video_codec_state_unref);
  hi10dec_drop_pool (self);
}

static gboolean
gst_hi10dec_set_format (GstVideoDecoder * decoder, GstVideoCodecState * state)
{
  GstHi10Dec *self = GST_HI10DEC (decoder);
  AVCodecContext *codec;
  GstMapInfo map;

  gst_hi10dec_finish (decoder);
  hi10dec_close (self);
  codec = avcodec_alloc_context3 (avcodec_find_decoder (AV_CODEC_ID_H264));
  codec->thread_count = hi10dec_threads ();
  codec->thread_type = FF_THREAD_FRAME;
  codec->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
  if (state->codec_data != NULL && gst_buffer_map (state->codec_data, &map, GST_MAP_READ)) {
    codec->extradata = av_mallocz (map.size + AV_INPUT_BUFFER_PADDING_SIZE);
    codec->extradata_size = map.size;
    memcpy (codec->extradata, map.data, map.size);
    gst_buffer_unmap (state->codec_data, &map);
  }
  if (avcodec_open2 (codec, NULL, NULL) < 0) {
    avcodec_free_context (&codec);
    return FALSE;
  }
  self->codec = codec;
  self->input_state = gst_video_codec_state_ref (state);
  GST_INFO_OBJECT (self, "%d threads for %" GST_PTR_FORMAT, codec->thread_count, state->caps);
  return TRUE;
}

static gboolean
gst_hi10dec_stop (GstVideoDecoder * decoder)
{
  hi10dec_close (GST_HI10DEC (decoder));
  return TRUE;
}

static gboolean
gst_hi10dec_sink_event (GstVideoDecoder * decoder, GstEvent * event)
{
  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_START)
    hi10dec_set_flushing (GST_HI10DEC (decoder), TRUE);
  else if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP)
    hi10dec_set_flushing (GST_HI10DEC (decoder), FALSE);
  return GST_VIDEO_DECODER_CLASS (gst_hi10dec_parent_class)->sink_event (decoder, event);
}

static GstStateChangeReturn
gst_hi10dec_change_state (GstElement * element, GstStateChange transition)
{
  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED)
    hi10dec_set_flushing (GST_HI10DEC (element), FALSE);
  else if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    hi10dec_set_flushing (GST_HI10DEC (element), TRUE);
  return GST_ELEMENT_CLASS (gst_hi10dec_parent_class)->change_state (element, transition);
}

static void
gst_hi10dec_finalize (GObject * object)
{
  GstHi10Dec *self = GST_HI10DEC (object);

  av_packet_free (&self->packet);
  av_frame_free (&self->frame);
  g_mutex_clear (&self->pool_lock);
  G_OBJECT_CLASS (gst_hi10dec_parent_class)->finalize (object);
}

static void
gst_hi10dec_init (GstHi10Dec * self)
{
  self->packet = av_packet_alloc ();
  self->frame = av_frame_alloc ();
  g_mutex_init (&self->pool_lock);
  gst_video_decoder_set_packetized (GST_VIDEO_DECODER (self), TRUE);
  gst_video_decoder_set_needs_format (GST_VIDEO_DECODER (self), TRUE);
}

static void
gst_hi10dec_class_init (GstHi10DecClass * klass)
{
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstVideoDecoderClass *decoder_class = GST_VIDEO_DECODER_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = gst_hi10dec_finalize;
  element_class->change_state = gst_hi10dec_change_state;
  decoder_class->set_format = gst_hi10dec_set_format;
  decoder_class->handle_frame = gst_hi10dec_handle_frame;
  decoder_class->finish = gst_hi10dec_finish;
  decoder_class->drain = gst_hi10dec_finish;
  decoder_class->flush = gst_hi10dec_flush;
  decoder_class->stop = gst_hi10dec_stop;
  decoder_class->sink_event = gst_hi10dec_sink_event;
  gst_element_class_add_static_pad_template (element_class, &sink_template);
  gst_element_class_add_static_pad_template (element_class, &src_template);
  gst_element_class_set_static_metadata (element_class, "10-bit H.264 decoder",
      "Codec/Decoder/Video", "Decodes 10-bit H.264 on the processor for LG's video sink",
      "dts_restore_plus");
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (hi10dec_debug, "hi10dec", 0, "10-bit H.264 decoder");
  av_log_set_level (AV_LOG_QUIET);      /* this copy of FFmpeg only, a damaged film fills the log */
  if (!lx_open ()) {
    GST_WARNING ("not the video sink of webOS 25, 10-bit H.264 stays as it was");
    return TRUE;
  }
  /* Above LG's lxvideodec (256) and dvbin (291), which take every H.264. */
  return gst_element_register (plugin, "hi10dec", 300, GST_TYPE_HI10DEC);
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR, hi10dec,
    "10-bit H.264 on the processor", plugin_init, VERSION, "LGPL", GST_PACKAGE_NAME,
    GST_PACKAGE_ORIGIN)
