#define _GNU_SOURCE
#include "../../src/native-cmv40-policy.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void write_value(const char *path, const char *value, mode_t mode) {
  int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, mode);
  assert(fd >= 0);
  assert(write(fd, value, strlen(value)) == (ssize_t)strlen(value));
  assert(fchmod(fd, mode) == 0);
  assert(close(fd) == 0);
}
int main(void) {
  char dir[] = "/tmp/cmv40-policy-XXXXXX", path[128], linkpath[128];
  assert(mkdtemp(dir));
  snprintf(path,sizeof path,"%s/mode",dir);
  snprintf(linkpath,sizeof linkpath,"%s/link",dir);
  assert(cmv40_read_policy(path,getuid()) == CMV40_OFF);
  write_value(path,"all\n",0644);
  assert(cmv40_read_policy(path,getuid()) == CMV40_ALL);
  write_value(path,"no-l2\n",0644);
  assert(cmv40_read_policy(path,getuid()) == CMV40_NO_L2);
  write_value(path,"all",0644);
  assert(cmv40_read_policy(path,getuid()) == CMV40_ALL);
  write_value(path,"no-l2",0644);
  assert(cmv40_read_policy(path,getuid()) == CMV40_NO_L2);
  assert(cmv40_read_policy(path,getuid()+1) == CMV40_OFF);
  write_value(path,"all\n",0666);
  assert(cmv40_read_policy(path,getuid()) == CMV40_OFF);
  write_value(path,"all\n",0644);
  assert(symlink(path,linkpath)==0);
  assert(cmv40_read_policy(linkpath,getuid()) == CMV40_OFF);
  assert(unlink(linkpath)==0);
  assert(mkfifo(linkpath,0600)==0);
  assert(cmv40_read_policy(linkpath,getuid()) == CMV40_OFF);
  assert(unlink(linkpath)==0);
  const char *invalid[] = {"", "off", "ALL", "no-l2\nall", "all ", "all\n\n", "all\nmore than 16 characters"};
  for (size_t i=0;i<sizeof invalid/sizeof *invalid;i++) {
    write_value(path,invalid[i],0644);
    assert(cmv40_read_policy(path,getuid()) == CMV40_OFF);
  }
  assert(unlink(path)==0);
  assert(rmdir(dir)==0);
  puts("PASS: all 16 policy cases (off, all, no-l2, invalid, wrong owner, writable, symlink, FIFO)");
}
