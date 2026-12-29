/* For test-lgsink-acmod.c: what matters of LG's audio sink. Built with -DLIBAA it is
 * LG's audio library instead, which notes what each event finally said. */
#ifdef LIBAA
#include <string.h>
typedef struct { const char *name; int acmod; } Event;
int seen[2][8], pushes[2];
char main_src, bypass_src;
const char *aud_event_name (Event *event) { return event->name; }
int aud_event_value_set_int (Event *event, const char *name, int value)
{
  if (!strcmp (name, "acmod")) event->acmod = value;
  return 0;
}
int module_appsrc_push_event (void *src, Event *event)
{
  int path = src == &bypass_src;
  seen[path][pushes[path]++] = event->acmod;
  return 0;
}
#else
typedef struct { const char *name; int acmod; } Event;
extern char main_src, bypass_src;
extern const char *aud_event_name (Event *event);
extern int aud_event_value_set_int (Event *event, const char *name, int value);
extern int module_appsrc_push_event (void *src, Event *event);

/* lgao_push_first_event for more than 2 channels with pcm-multi-ch on */
void lgsink_start (void)
{
  Event event = { "", 0 }, bypass = { "", 0 };
  event.name = bypass.name = "first";
  aud_event_value_set_int (&event, "acmod", 7);
  aud_event_value_set_int (&bypass, "acmod", 7);
  if (aud_event_name (&event))
    module_appsrc_push_event (&main_src, &event);
  module_appsrc_push_event (&bypass_src, &bypass);
}

/* lgao_flush: not a start event */
void lgsink_flush (void)
{
  Event event = { "flush", 7 };
  module_appsrc_push_event (&bypass_src, &event);
  module_appsrc_push_event (&main_src, &event);
}
#endif
