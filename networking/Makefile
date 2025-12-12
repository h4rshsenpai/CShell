CC=gcc
CFLAGS=-Wall -Wextra -O2 -g
LDFLAGS=-lcrypto
OUTDIR=bin

SRCS_COMMON=common.c sham.h

all: $(OUTDIR)/server $(OUTDIR)/client

$(OUTDIR):
	mkdir -p $(OUTDIR)

client.o: client.c sham.h
	$(CC) $(CFLAGS) -c client.c -o client.o

server.o: server.c sham.h
	$(CC) $(CFLAGS) -c server.c -o server.o

common.o: common.c sham.h
	$(CC) $(CFLAGS) -c common.c -o common.o

$(OUTDIR)/server: $(OUTDIR) server.o common.o
	$(CC) $(CFLAGS) server.o common.o -o $@ $(LDFLAGS)

$(OUTDIR)/client: $(OUTDIR) client.o common.o
	$(CC) $(CFLAGS) client.o common.o -o $@ $(LDFLAGS)

clean:
	rm -f *.o
	rm -rf $(OUTDIR)
