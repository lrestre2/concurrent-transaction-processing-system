/* client.c - Concurrent Transaction Processing Client
 * Reads and executes transactions from input file via TCP sockets.
 * Decomposes high-level DB operations into block-level read/write requests
 * sent to the server for concurrency-controlled execution.
 */
