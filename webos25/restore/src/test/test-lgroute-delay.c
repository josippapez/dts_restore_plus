#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sound/asound.h>

/* The driver's own state: ADEC0-3 and the first output's delay. */
static long input[4] = {0,95,0,0}, output0 = 7;
static unsigned count = 40;
static int type = SNDRV_CTL_ELEM_TYPE_INTEGER, missing, open_fails, write_fails, writes, shifted;
static int fake_open(const char *name,int flags)
{
  assert(!strcmp(name,"/dev/snd/controlC0"));
  if(open_fails){errno=ENOENT;return -1;}
  return open("/dev/null",flags);
}
static int fake_ioctl(int fd,unsigned long command,...)
{
  (void)fd;
  va_list args;va_start(args,command);void *argument=va_arg(args,void *);va_end(args);
  if(command==SNDRV_CTL_IOCTL_ELEM_INFO){
    struct snd_ctl_elem_info *info=argument;
    assert(!strcmp((char *)info->id.name,"Delay InputOutput"));
    if(missing){errno=ENOENT;return -1;}
    info->type=type;info->count=count;info->access=SNDRV_CTL_ELEM_ACCESS_READWRITE;return 0;
  }
  struct snd_ctl_elem_value *value=argument;long *v=value->value.integer.value;
  if(command==SNDRV_CTL_IOCTL_ELEM_WRITE){
    writes++;
    if(write_fails){errno=EIO;return -1;}
    /* {input, port, ms, output, ms}; output 0 is LG's "no output". */
    assert(v[0]==1&&v[1]>=0&&v[1]<4&&v[2]>=0&&v[2]<=250&&v[3]==0&&v[4]==0);
    input[v[1]]=v[2];return 0;
  }
  assert(command==SNDRV_CTL_IOCTL_ELEM_READ);
  for(int i=0;i<4;i++){v[2*i]=i+shifted;v[2*i+1]=input[i];}
  v[26]=output0;return 0;
}
#define ioctl fake_ioctl
#define open fake_open
#include "../lgroute-delay.c"
#undef open
#undef ioctl

int main(void)
{
  assert(lgroute_delay_get(0)==0&&lgroute_delay_get(1)==95);
  assert(!lgroute_delay_set(1,0)&&writes==1&&input[1]==0&&output0==7);
  assert(!lgroute_delay_set(0,64)&&input[0]==64&&lgroute_delay_get(0)==64);
  assert(lgroute_delay_get(-1)<0&&lgroute_delay_get(4)<0);
  assert(lgroute_delay_set(4,0)<0&&lgroute_delay_set(0,-1)<0&&lgroute_delay_set(0,251)<0&&writes==2);
  for(count=37;count<=42;count++)assert(lgroute_delay_get(0)==64);
  count=5;assert(lgroute_delay_get(0)<0&&lgroute_delay_set(0,0)<0);count=40;
  type=SNDRV_CTL_ELEM_TYPE_BOOLEAN;assert(lgroute_delay_get(0)<0&&lgroute_delay_set(0,0)<0);type=SNDRV_CTL_ELEM_TYPE_INTEGER;
  missing=1;assert(lgroute_delay_get(0)<0&&lgroute_delay_set(0,0)<0);missing=0;
  open_fails=1;assert(lgroute_delay_get(0)<0&&lgroute_delay_set(0,0)<0);open_fails=0;
  shifted=1;assert(lgroute_delay_get(0)<0);shifted=0;     /* another layout is not read as a delay */
  input[0]=300;assert(lgroute_delay_get(0)<0);input[0]=64;
  assert(writes==2);
  write_fails=1;assert(lgroute_delay_set(0,0)<0&&input[0]==64);write_fails=0;
  puts("LG sound delay: per-renderer read and write, outputs untouched, other layouts refused pass");
  return 0;
}
