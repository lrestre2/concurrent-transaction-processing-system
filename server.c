/**
 * server.c 
 * 
 * CPSC-375 ASSIGNMENT 6
 * Aleksandra Postolov, Liu Restrepo Sanabria
 * 2026-04-06
 * 
 * Concurrent Transaction Processing Server
 * Multithreaded server with Strict 2PL concurrency control.
 * Uses POSIX message queues, mutexes, and condition variables
 * to coordinate worker threads and manage disk access.
 */