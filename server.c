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

/* Libraries required for the server side of project*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <mqueue.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* header file of database for disk functions */
#include <mydb.h>

/* define codes for various client requests*/
#define READ_REQ    0
#define WRITE_REQ   1
#define COMMIT_REQ  2
#define SHUTDOWN    3

/* defining block and disk size (256 bytes) */
#define BLKSIZE     256
#define DISKSIZE    256

/* define lock constants */
#define READ_LOCK   0
#define WRITE_LOCK  1
#define FREE        -1

/* define some variables (might change) */
#define NUM_WORKERS 4
#define PORT        8080
#define MQ_NAME     "/txn_queue"
#define MAX_RETRIES 10

/* request type */
typedef struct {
    int type;
    int tid;
    int blockno;
    char buffer[BLKSIZE];
} request_t;

/* response type */
typedef struct {
    int status;
    char buffer[BLKSIZE];
} response_t;

/* type for message queue message */
typedef struct {
    int type;
    int tid;
    int blockno;
    char buffer[BLKSIZE];
    int client_fd;          /* socket fd to respond to */
} mq_msg_t;

/* type for lock request */
typedef struct lock_request {
    int tid;
    int mode;
    struct lock_request *next;
} lock_request_t;

/* type for lock entry */
typedef struct {
    int blockno;
    int lock_mode;
    int holder_count;
    int holders[10];
    lock_request_t *waiting;
    pthread_cond_t cond;
} lock_entry_t;

/* global lock table */
lock_entry_t lock_table[DISKSIZE];
pthread_mutex_t lock_table_mutex;

/* condition variable for relation-not-found retry */
pthread_cond_t relation_ready;
pthread_mutex_t relation_mutex;

/* shared message queue */
mqd_t mq;

/* worker thread pool */
pthread_t workers[NUM_WORKERS];

/* shutdown flag */
int shutdown_count = 0;
pthread_mutex_t shutdown_mutex;