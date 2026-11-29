# Native cc on Minerva accepts -i for split instruction/data space.
CC=cc
CFLAGS=-O
LDFLAGS=-i
OBJS=main.o client.o net.o crypto.o self.o

all: dpak

dpak: $(OBJS)
	$(CC) $(LDFLAGS) -o dpak $(OBJS)

main.o: main.c pkg.h net.h
client.o: client.c pkg.h mantext.h
crypto.o: crypto.c net.h
net.o: net.c net.h
self.o: self.c net.h

clean:
	rm -f dpak $(OBJS)
