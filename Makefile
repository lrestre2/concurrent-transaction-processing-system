# Makefile
# 
# CPSC-375 ASSIGNMENT 6
# Aleksandra Postolov, Liu Restrepo Sanabria
# 2026-04-06
# 
# Build configuration for the concurrent transaction processing system.
# Compiles the multithreaded server with POSIX threads and realtime library,
# and the client program. The -DSERVER_BUILD flag prevents mydb.c from
# including its own main() function when linked with the server.
CC	= gcc
CFLAGS	= -Wall -g

all: server client

server: server.c mydb.c
	$(CC) $(CFLAGS) -DSERVER_BUILD -o server server.c mydb.c -lpthread -lrt

client: client.c
	$(CC) $(CFLAGS) -o client client.c

clean:
	rm -f server client

cleandb:
	rm -f mydb