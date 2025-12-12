#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

// Simple test program for getreadcount syscall
int
main(int argc, char *argv[])
{
  int fd;
  char buf[128];
  int n;
  uint64 before, after;

  printf("[readcount] starting test\n");
  before = getreadcount();
  printf("initial getreadcount: %lu\n", before);

  // open a file; default to README in root FS
  const char *path = "README";
  if(argc > 1) path = argv[1];

  fd = open(path, 0); // O_RDONLY
  if(fd < 0){
    printf("failed to open %s\n", path);
    exit(1);
  }

  // read exactly 100 bytes (or until EOF if shorter)
  int toread = 100;
  int total = 0;
  while(toread > 0){
    n = read(fd, buf, toread < sizeof(buf) ? toread : sizeof(buf));
    if(n <= 0) break;
    total += n;
    toread -= n;
  }
  close(fd);

  after = getreadcount();
  printf("after getreadcount:  %lu\n", after);
  printf("bytes read by this program: %d\n", total);

  if(after - before == (uint64)total){
    printf("OK: global count increased by %d bytes\n", total);
  } else {
    printf("NOTE: increase observed = %lu (may differ if other reads happened concurrently)\n", (after - before));
  }

  exit(0);
}
