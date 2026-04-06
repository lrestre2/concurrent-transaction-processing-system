CC	= gcc
CFLAGS	= -Wall -g

all: server client

server: server.c mydb.c
	$(CC) $(CFLAGS) -DNO_MAIN -o server server.c mydb.c -lpthread -lrt

client: client.c
	$(CC) $(CFLAGS) -o client client.c

clean:
	rm -f server client

cleandb:
	rm -f mydb