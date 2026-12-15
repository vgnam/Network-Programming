CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -O2 -D_FILE_OFFSET_BITS=64

SERVER_SOURCES = TCP_Server/server.c TCP_Server/account.c TCP_Server/group.c TCP_Server/file.c

.PHONY: all clean

# "make" builds both programs at the same time
all: server client

server: $(SERVER_SOURCES) TCP_Server/server.h
	$(CC) $(CFLAGS) -o $@ $(SERVER_SOURCES)

client: TCP_Client/client.c
	$(CC) $(CFLAGS) -o $@ TCP_Client/client.c

clean:
	rm -f server client
