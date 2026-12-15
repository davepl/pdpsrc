CC=cc
CFLAGS=-O
all: guestbookd
guestbookd: guestbookd.c
	${CC} ${CFLAGS} -o guestbookd guestbookd.c
clean:
	rm -f guestbookd guestbookd.o

publisher: publisher.c
	${CC} ${CFLAGS} -o publisher publisher.c
