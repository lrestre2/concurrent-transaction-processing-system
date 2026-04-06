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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <mqueue.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/types.h>
#include <signal.h>

/* header file of database for disk functions */
#include "mydb.h"

/* define codes for various client requests*/
#define READ_REQ    0
#define WRITE_REQ   1
#define COMMIT_REQ  2
#define SHUTDOWN    3

/* define lock constants */
#define READ_LOCK   0
#define WRITE_LOCK  1
#define FREE        -1

/* define some variables (might change) */
#define NUM_WORKERS 4
#define PORT        9538
#define MQ_NAME     "/txn_queue"
#define MAX_RETRIES 10

/* sentinel block for command transfers */
#define TRANSF_BLOCK (BLKSIZE - 1)  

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

/* checks if a transaction already holds a lock on a block
 * returns 1 if found, 0 if not */
static int holder_has_lock(lock_entry_t *entry, int tid) {
    for (int i = 0; i < entry->holder_count; i++) {
        if (entry->holders[i] == tid)
            return 1;
    }
    return 0;
}

/* adds a transaction to the holders array of a lock entry */
static void holder_add(lock_entry_t *entry, int tid) {
    if (entry->holder_count < 10)
        entry->holders[entry->holder_count++] = tid;
}

/* removes a transaction from the holders array of a lock entry 
 * fills the gap by swapping with the last element */
static void holder_remove(lock_entry_t *entry, int tid) {
    for (int i = 0; i < entry->holder_count; i++) {
        if (entry->holders[i] == tid) {
            entry->holders[i] = entry->holders[--entry->holder_count];
            return;
        }
    }
}

/* appends a new lock request to the tail of the waiting queue
 * for a given lock entry */
static void enqueue_waiter(lock_entry_t *entry, int tid, int mode) {
    lock_request_t *req = malloc(sizeof(lock_request_t));
    req->tid = tid;
    req->mode = mode;
    req->next = NULL;

    if (!entry->waiting) {
        entry->waiting = req;
        return;
    }

    lock_request_t *tail = entry->waiting;
    while(tail->next)
        tail = tail->next;

    tail->next = req;
}

/* removes and returns the head of the waiting queue
 * for a given lock entry */
static lock_request_t *dequeue_waiter(lock_entry_t *entry) {
    if (!entry->waiting)
        return NULL;
    lock_request_t *req = entry->waiting;
    entry->waiting = req->next;
    return req;
}
 
/* requests a lock on a block for a transaction in the given mode
 * blocks if the lock is unavailable until it can be granted */
int lock_acquire(int tid, int blockno, int mode) {
    pthread_mutex_lock(&lock_table_mutex);
    lock_entry_t *entry = &lock_table[blockno];

    /* if tid already holds a lock on this block */
    if(holder_has_lock(entry, tid)) {
        /* if upgrade needed from read to write */
        if(mode == WRITE_LOCK && entry->lock_mode == READ_LOCK) {
            enqueue_waiter(entry, tid, mode);
            while(entry->holder_count > 1)
                pthread_cond_wait(&entry->cond, &lock_table_mutex);
            lock_request_t *granted = dequeue_waiter(entry);
            free(granted);
            entry->lock_mode = WRITE_LOCK;
        }
        pthread_mutex_unlock(&lock_table_mutex);
        return 1;
    }

    /* if block is free, grant immediately */
    if (entry->lock_mode == FREE) {
        entry->lock_mode = mode;
        holder_add(entry, tid);
        pthread_mutex_unlock(&lock_table_mutex);
        return 1;
    }

    /* if shared read lock and no waiters, grant immediately */
    if(mode == READ_LOCK && entry->lock_mode == READ_LOCK && !entry->waiting) {
        holder_add(entry, tid);
        pthread_mutex_unlock(&lock_table_mutex);
        return 1;
    }

    /* otherwise enqueue and sleep until granted */
    enqueue_waiter(entry, tid, mode);
    while(1){
        pthread_cond_wait(&entry->cond, &lock_table_mutex);

        /* check if we are at the front of the queue... */
        lock_request_t *front = entry->waiting;
        if (!front || front->tid != tid)
            continue;

        /* check if lock can be granted now */
        if (entry->lock_mode == FREE || 
            (mode == READ_LOCK && entry->lock_mode == READ_LOCK && !entry->waiting->next)) {
                lock_request_t *granted = dequeue_waiter(entry);
                free(granted);
                if(entry->lock_mode == FREE)
                    entry->lock_mode = mode;
                holder_add(entry, tid);
                pthread_mutex_unlock(&lock_table_mutex);
                return 1;
            }
    }
}

/* releases the lock held by a transaction on a block
 * wakes up any waiting transactions after releasing */
void lock_release(int tid, int blockno) {
    pthread_mutex_lock(&lock_table_mutex);
    lock_entry_t *entry = &lock_table[blockno];

    if(!holder_has_lock(entry, tid)) {
        pthread_mutex_unlock(&lock_table_mutex);
        return;
    }

    holder_remove(entry, tid);
    if(entry->holder_count == 0)
        entry->lock_mode = FREE;

    pthread_cond_broadcast(&entry->cond);
    pthread_mutex_unlock(&lock_table_mutex);
}

/* releases all locks held by a transaction at commit time */
void release_all_locks(int tid) {
    for (int i = 0; i < DISKSIZE; i++)
        lock_release(tid, i);
}

/* redirects stdin to read from a string buffer so mydb functions
 * can consume arguments without modifying their internals */
static void redirect_stdin_from_string(const char *str, int *saved_fd) {
    int pipefd[2];
    pipe(pipefd);
    write(pipefd[1], str, strlen(str));
    close(pipefd[1]);
    *saved_fd = dup(STDIN_FILENO);
    dup2(pipefd[0], STDIN_FILENO);
    close(pipefd[0]);
}

/* restores stdin back to its original file descriptor */
static void restore_stdin(int saved_fd) {
    dup2(saved_fd, STDIN_FILENO);
    close(saved_fd);
}

/* parses the command string and calls the appropriate mydb function
 * captures output into result_buffer for PR and relational algebra ops */
static void execute_command(const char *command, char *result_buffer) {
    char verb[8];
    sscanf(command, "%7s", verb);

    /* args pointer skips past the verb to the arguments */
    const char *args = command + strlen(verb);
    while (*args == ' ') args++;

    int saved_fd = -1;

    /* capture stdout for commands that produce output */
    int pipefd[2] = {-1, -1};
    int saved_stdout = -1;
    int needs_output = (strcmp(verb, "PR") == 0 || strcmp(verb, "SL") == 0 ||
                        strcmp(verb, "PJ") == 0 || strcmp(verb, "UN") == 0 ||
                        strcmp(verb, "DF") == 0 || strcmp(verb, "NJ") == 0);

    if (needs_output) {
        pipe(pipefd);
        saved_stdout = dup(STDOUT_FILENO);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
    }

    /* redirect stdin to the argument string and call the right function */
    redirect_stdin_from_string(args, &saved_fd);

    if      (strcmp(verb, "CR") == 0) create();
    else if (strcmp(verb, "DE") == 0) delete_func();
    else if (strcmp(verb, "IN") == 0) insert();
    else if (strcmp(verb, "RM") == 0) remove_func();
    else if (strcmp(verb, "UP") == 0) update();
    else if (strcmp(verb, "PR") == 0) print();
    else if (strcmp(verb, "SL") == 0) selection();
    else if (strcmp(verb, "PJ") == 0) projection();
    else if (strcmp(verb, "UN") == 0) union_func();
    else if (strcmp(verb, "DF") == 0) difference();
    else if (strcmp(verb, "NJ") == 0) naturaljoin();

    restore_stdin(saved_fd);

    /* collect output if needed */
    if (needs_output) {
        fflush(stdout);
        dup2(saved_stdout, STDOUT_FILENO);
        close(saved_stdout);
        int n = read(pipefd[0], result_buffer, BLKSIZE - 1);
        if (n > 0) result_buffer[n] = '\0';
        close(pipefd[0]);
    }
}

/* sends a response back to the client over TCP 
 * status is 1 for success and 0 for failure 
 * data is copied into the repsonse buffer if not NULL */
static void send_response(int client_fd, int status, char *data) {
    response_t resp;
    memset(&resp, 0, sizeof(resp));
    resp.status = status;
    if (data)
        memcpy(resp.buffer, data, BLKSIZE);
    send(client_fd, &resp, sizeof(resp), 0);
}

/* pull messages from the queue and process them
 * handles, read, write, comit, and shutdown requests */
static void *worker_thread(void *arg) {
    (void)arg;
    mq_msg_t msg;

    while(1) {
        /* block until a message arrives in the queue */
        if (mq_receive(mq, (char *)&msg, sizeof(msg), NULL) < 0) {
            perror("mq_receive");
            continue;
        }

        /* if shutdown, rebroadcast so other workers also see it, then exit */
        if (msg.type == SHUTDOWN) {
            mq_send(mq, (char *)&msg, sizeof(msg), 0);
            break;
        }

        /* commit: release all locks held by this transaction and confirm */
        if(msg.type == COMMIT_REQ) {
            release_all_locks(msg.tid);
            send_response(msg.client_fd, 1, NULL);
            continue;
        }

        /* read request: acquire shared lock, read blcok, send data back */
        if(msg.type == READ_REQ) {
            lock_acquire(msg.tid, msg.blockno, READ_LOCK);
            char buf[BLKSIZE];
            diskread(msg.blockno, buf);
            send_response(msg.client_fd, 1, buf);
            continue;
        }

        /* write request: check if it's a command or a raw block write */
        if (msg.type == WRITE_REQ) {
            if (msg.blockno == TRANSF_BLOCK) {
                /* command transfer, so execute against the database */
                char verb[8];
                sscanf(msg.buffer, "%7s", verb);

                /* wait if relation doesn't exist yet (race condition guard) */
                pthread_mutex_lock(&relation_mutex);
                if (strcmp(verb, "CR") != 0) {
                    char relname[9];
                    sscanf(msg.buffer + strlen(verb) + 1, "%8s", relname);
                    int retries = 0;
                    while (!findname(relname) && retries < MAX_RETRIES) {
                        pthread_cond_wait(&relation_ready, &relation_mutex);
                        retries++;
                    }
                }

                char result[BLKSIZE];
                memset(result, 0, BLKSIZE);
                execute_command(msg.buffer, result);

                /* if CR was just executed, wake up any threads waiting for it */
                if (strcmp(verb, "CR") == 0)
                    pthread_cond_broadcast(&relation_ready);

                pthread_mutex_unlock(&relation_mutex);
                send_response(msg.client_fd, 1, result);
            } else {
                /* raw block write, so acquire lock and write to disk */
                lock_acquire(msg.tid, msg.blockno, WRITE_LOCK);
                diskwrite(msg.blockno, msg.buffer);
                send_response(msg.client_fd, 1, NULL);
            }
            continue;
        }
    }
    return NULL;
}

/* handles one client connection. receives requests over TCP
 * and forwards them to the worker queue via the message queue
 * spawned as a separate therad of each connect client */
static void *receiver_thread(void *arg) {
    int client_fd = (int)(intptr_t)arg;
    request_t req;

    while(1) {
        /* block until a full request arrives from the client */
        int n = recv(client_fd, &req, sizeof(req), MSG_WAITALL);
        if(n <= 0)
            break;

        /* if client is done, increment shutdown counter */
        if (req.type == SHUTDOWN) {
            send_response(client_fd, 1, NULL);

            pthread_mutex_lock(&shutdown_mutex);
            shutdown_count++;
            int all_done = (shutdown_count >= 4);
            pthread_mutex_unlock(&shutdown_mutex);

            /* if all clients have shut down, tell workers to stop */
            if(all_done) {
                mq_msg_t msg;
                memset(&msg, 0, sizeof(msg));
                msg.type = SHUTDOWN;
                mq_send(mq, (char*)&msg, sizeof(msg), 0);
            }
            break;
        }

        /* package the request into a queue message and enqueue it */
        mq_msg_t msg;
        memset(&msg, 0, sizeof(msg));
        msg.type        = req.type;
        msg.tid         = req.tid;
        msg.blockno     = req.blockno;
        msg.client_fd   = client_fd;
        memcpy(msg.buffer, req.buffer, BLKSIZE);

        if (mq_send(mq, (char *)&msg, sizeof(msg), 0) < 0)
            perror("mq_send");
    }

    close(client_fd);
    return NULL;
}

/* MAIN LOOP IS HERE, REMOVE FROM MYDB */
int main(int argc, char *argv[]) {
    /* ensure input file was provided */
    if (argc < 2) {
        fprintf(stderr, "Usage: ./server <inputfile>\n");
        exit(1);
    }

    /* initialise all mutexes and cond. variables */
    pthread_mutex_init(&lock_table_mutex, NULL);
    pthread_mutex_init(&shutdown_mutex, NULL);
    pthread_mutex_init(&relation_mutex, NULL);
    pthread_cond_init(&relation_ready, NULL);

    /* prevent zombie child processes */
    signal(SIGCHLD, SIG_IGN);

    /* initialise the disk */
    disksetup();

    /* initialise every lock table entry */
    for (int i = 0; i < DISKSIZE; i++) {
        lock_table[i].blockno       = i;
        lock_table[i].lock_mode     = FREE;
        lock_table[i].holder_count  = 0;
        lock_table[i].waiting       = NULL;
        pthread_cond_init(&lock_table[i].cond, NULL);
    }

    /* remove any leftover queue from a previous run, then create fresh */
    mq_unlink(MQ_NAME);
    struct mq_attr attr;
    memset(&attr, 0, sizeof(attr));

    attr.mq_maxmsg  = 10;
    attr.mq_msgsize = sizeof(mq_msg_t);

    mq = mq_open(MQ_NAME, O_CREAT | O_RDWR, 0666, &attr);
    if (mq == (mqd_t)-1) {
        perror("mq_open");
        exit(1);
    }

    /* create the TCP listening socket */
    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        exit(1);
    }

    /* allow quick port reuse after restart */
    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));

    addr.sin_family         = AF_INET;
    addr.sin_addr.s_addr    = INADDR_ANY;
    addr.sin_port           = htons(PORT);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        exit(1);
    }
    listen(server_fd, 16);

    /* spawn the worker thread pool */
    for (int i = 0; i < NUM_WORKERS; i++) {
        if (pthread_create(&workers[i], NULL, worker_thread, NULL) != 0) {
            perror("pthread_create worker");
            exit(1);
        }
    }

    /* fork and exec one client process per client */
    for (int i = 1; i <= 4; i++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            exit(1);
        }
        if (pid == 0) {
            /* child: redirect stdin to the input file then exec client */
            int fd = open(argv[1], O_RDONLY);
            if (fd < 0) {
                perror("open input file");
                exit(1);
            }
            dup2(fd, STDIN_FILENO);
            close(fd);

            char id[4];
            snprintf(id, sizeof(id), "%d", i);
            execl("./client", "client", id, NULL);
            perror("execl");
            exit(1);
        }
    }

    /* accept loop; spawn a receiver thread for each client connection */
    while(1) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);
        int client_fd = accept(server_fd, (struct sockaddr *)&client_addr, &addr_len);
        if(client_fd < 0) {
            perror("accept");
            continue;
        }

        pthread_t tid;
        pthread_create(&tid, NULL, receiver_thread, (void *)(intptr_t)client_fd);
        pthread_detach(tid);

        /* once all clients are done, stop accepting */
        pthread_mutex_lock(&shutdown_mutex);
        int all_done = (shutdown_count >= 4);
        pthread_mutex_unlock(&shutdown_mutex);
        if(all_done)
            break;
    }

    /* wait for all workers to finish */
    for (int i = 0; i < NUM_WORKERS; i++)
        pthread_join(workers[i], NULL);

    /* cleanup */
    mq_close(mq);
    mq_unlink(MQ_NAME);
    close(server_fd);
    return 0;
}