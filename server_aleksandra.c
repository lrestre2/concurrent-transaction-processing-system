 #include <stdio.h>                  
#include <stdlib.h>                 
#include <string.h>                 
#include <unistd.h>              
#include <fcntl.h>  
#include <pthread.h>               
#include <sys/types.h>             
#include <sys/wait.h>              
#include <sys/socket.h>         
#include <netinet/in.h>          
#include <arpa/inet.h>            
#include <time.h>        

#include "mydb.h"                    

#define READ_REQ   0                 
#define WRITE_REQ  1                 
#define COMMIT_REQ 2                 
#define SHUTDOWN   3                  

#define PORT       9538                   

#define FREE       -1                     //not locked
#define READ_LOCK   0                     //shared lock
#define WRITE_LOCK  1                     //exclusive lock

#define NUM_CLIENTS  4                    //num of client processes to fork
#define NUM_WORKERS  8                    //num of worker threads 

#define TRANSF_BLOCK (BLKSIZE - 1)        //holds command strings

#define QUEUE_MAX    256                  //max messages in the in-memory queue
#define MAX_RETRIES  60                   //max retries waiting for a relation to exist

typedef struct{
    int type;                       //request type: READ_REQ, WRITE_REQ, etc.
    int tid;                        //transaction identifier
    int blockno;                    //disk block number
    char buffer[BLKSIZE];           //data buffer for read/write operations
} request_t;

typedef struct{
    int status;                     //1 = success, 0 = failure
    char buffer[BLKSIZE];           //returned data for read operations
} response_t;                     

typedef struct{
    int type;                       //READ_REQ, WRITE_REQ, COMMIT_REQ, or SHUTDOWN
    int tid;                        //transaction id 
    int blockno;                    //disk block num
    int client_sock;                //client socket fd so the worker can reply
    char buffer[BLKSIZE];        
} mq_msg_t;                      

typedef struct{
    mq_msg_t messages[QUEUE_MAX];   //circular buffer of messages
    int head;                       //index of next message to read
    int tail;                       //index of next slot to write
    int count;                      //number of messages currently in the queue
    pthread_mutex_t mutex;          //protects the queue
    pthread_cond_t not_empty;       //workers sleep here when queue is empty
} msg_queue_t;

static msg_queue_t msg_queue;       //the shared message queue

typedef struct lock_request{
    int tid;                        //transaction waiting for the lock
    int mode;                       //READ_LOCK or WRITE_LOCK
    struct lock_request *next;      //next transaction in the queue
} lock_request_t;            

typedef struct{
    int blockno;                    
    int lock_mode;                  //FREE, READ_LOCK, WRITE_LOCK
    int holder_count;               //num of transactions that hold the lock
    int holders[10];                //id of transactions holding the lock
    lock_request_t *waiting;        //queue of waiting transactions for the lock 
    pthread_cond_t cond;            //condition variable for workers to sleep when blocked
} lock_entry_t;                            

static lock_entry_t    lock_table[DISKSIZE];   //one entry per disk block
static pthread_mutex_t lock_table_mutex;       //mutex that protects the entire lock table

static pthread_mutex_t db_mutex;               //for catalog and disk access across workers
static pthread_cond_t  relation_cond;          //for workers to wake up when the relation is created

static pthread_t workers[NUM_WORKERS];       
static int       server_sock;                  //TCP listening socket

static int             clients_done = 0;       //num of clients that sent SHUTDOWN 
static pthread_mutex_t shutdown_mutex;         //protects clients_done 

static void queue_send(mq_msg_t *msg){
    pthread_mutex_lock(&msg_queue.mutex);
    msg_queue.messages[msg_queue.tail] = *msg;          //copy message into buffer
    msg_queue.tail = (msg_queue.tail + 1) % QUEUE_MAX;  //advance tail
    msg_queue.count++;
    pthread_cond_signal(&msg_queue.not_empty);           //wake one waiting worker
    pthread_mutex_unlock(&msg_queue.mutex);
}

static void queue_recv(mq_msg_t *msg){
    pthread_mutex_lock(&msg_queue.mutex);
    while(msg_queue.count == 0)                          //sleep if queue is empty
        pthread_cond_wait(&msg_queue.not_empty, &msg_queue.mutex);
    *msg = msg_queue.messages[msg_queue.head];           //copy message out
    msg_queue.head = (msg_queue.head + 1) % QUEUE_MAX;  //advance head
    msg_queue.count--;
    pthread_mutex_unlock(&msg_queue.mutex);
}

static void execute_command(char *command, char *resultbuffer){ 
    char instruct[8];
    sscanf(command, "%7s", instruct);

    char *args = command + strlen(instruct);
    while(*args == ' ')
        args++;

    //set mydb_input to fmemopen buffer instead of redirecting stdin globally
    //this avoids catalog corruption from stdout/stdin pipe interference
    FILE *buf = fmemopen((void *)args, strlen(args), "r");
    mydb_input = buf;

    int pipefd[2];
    int savestd = -1;
    if(strcmp(instruct, "PR") == 0){        //redirect stdout to pipe for PR output capture
        pipe(pipefd);
        savestd = dup(STDOUT_FILENO);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);                
    }

    if      (strcmp(instruct, "CR") == 0) create();
    else if (strcmp(instruct, "DE") == 0) delete_func();
    else if (strcmp(instruct, "IN") == 0) insert();
    else if (strcmp(instruct, "RM") == 0) remove_func();
    else if (strcmp(instruct, "UP") == 0) update();
    else if (strcmp(instruct, "PR") == 0) print();
    else if (strcmp(instruct, "SL") == 0) selection();
    else if (strcmp(instruct, "PJ") == 0) projection();
    else if (strcmp(instruct, "UN") == 0) union_func();
    else if (strcmp(instruct, "DF") == 0) difference();
    else if (strcmp(instruct, "NJ") == 0) naturaljoin();

    mydb_input = NULL;
    fclose(buf);

    if(strcmp(instruct, "PR") == 0){        //collect PR output from pipe
        fflush(stdout);
        dup2(savestd, STDOUT_FILENO);
        close(savestd);
        int n = read(pipefd[0], resultbuffer, BLKSIZE - 1);
        if(n > 0) 
            resultbuffer[n] = '\0';
        close(pipefd[0]);                   
    }
}

static int holder_has_lock(lock_entry_t *entry, int tid){ 
    for(int i = 0; i < entry->holder_count; i++)
        if(entry->holders[i] == tid) return 1;
    return 0;                                           
}

static void holder_add(lock_entry_t *entry, int tid){     
    if(entry->holder_count < 10)                            
        entry->holders[entry->holder_count++] = tid;
}

static void holder_remove(lock_entry_t *entry, int tid){  
    for(int i = 0; i < entry->holder_count; i++){           
        if(entry->holders[i] == tid){
            entry->holders[i] = entry->holders[--entry->holder_count];
            return;                                       
        }
    }
}

static void enqueue_waiter(lock_entry_t *entry, int tid, int mode){ 
    lock_request_t *request = malloc(sizeof(lock_request_t));
    request->tid = tid;           
    request->mode = mode;         
    request->next = NULL;

    if(!entry->waiting){ 
        entry->waiting = request; 
        return; 
    }

    lock_request_t *tail = entry->waiting; 
    while(tail->next)
        tail = tail->next;
    tail->next = request;
}

static lock_request_t *dequeue_waiter(lock_entry_t *entry){ 
    if(!entry->waiting)
        return NULL;
    lock_request_t *request = entry->waiting;
    entry->waiting = request->next;
    return request;                           
}

int lock_acquire(int tid, int blockno, int mode){
    pthread_mutex_lock(&lock_table_mutex);
    lock_entry_t *entry = &lock_table[blockno];

    if(holder_has_lock(entry, tid)){                    //already holds lock on this block
        if(mode == WRITE_LOCK && entry->lock_mode == READ_LOCK){
            while(entry->holder_count > 1){
                enqueue_waiter(entry, tid, mode);
                pthread_cond_wait(&entry->cond, &lock_table_mutex);
            }
            entry->lock_mode = WRITE_LOCK;
        }
        pthread_mutex_unlock(&lock_table_mutex);
        return 1;                                      
    }

    if(entry->lock_mode == FREE){                       //block free - grant immediately
        entry->lock_mode = mode;
        holder_add(entry, tid);
        pthread_mutex_unlock(&lock_table_mutex);
        return 1;                                    
    }

    if(mode == READ_LOCK && entry->lock_mode == READ_LOCK && !entry->waiting){
        holder_add(entry, tid);
        pthread_mutex_unlock(&lock_table_mutex);
        return 1;                                     
    }

    enqueue_waiter(entry, tid, mode);                   //must wait
    while(1){                                         
        pthread_cond_wait(&entry->cond, &lock_table_mutex);
        lock_request_t *front = entry->waiting;
        if(!front || front->tid != tid)
            continue;

        if((entry->lock_mode == FREE) || (mode == READ_LOCK && entry->lock_mode == READ_LOCK && !entry->waiting->next)){
            lock_request_t *granted = dequeue_waiter(entry);
            free(granted);
            if(entry->lock_mode == FREE)
                entry->lock_mode = mode;
            holder_add(entry, tid);
            pthread_mutex_unlock(&lock_table_mutex);
            return 1;                                         
        }
    }
    return 1;
}

void lock_release(int tid, int blockno){       
    pthread_mutex_lock(&lock_table_mutex);
    lock_entry_t *entry = &lock_table[blockno];

    if(!holder_has_lock(entry, tid)){
        pthread_mutex_unlock(&lock_table_mutex); 
        return; 
    }

    holder_remove(entry, tid);
    if(entry->holder_count == 0)
        entry->lock_mode = FREE;

    pthread_cond_broadcast(&entry->cond);
    pthread_mutex_unlock(&lock_table_mutex);
}

static void send_response(int client_sock, int status, char *data){
    response_t response;
    memset(&response, 0, sizeof(response));
    response.status = status;
    if(data)
        strncpy(response.buffer, data, BLKSIZE - 1);
    send(client_sock, &response, sizeof(response), 0);
}

static void *worker_thread(void *arg){    
    (void)arg;           
    mq_msg_t message;

    while(1){
        queue_recv(&message);                           //block until a message arrives

        if(message.type == SHUTDOWN){                   //poison pill - re-enqueue and exit
            queue_send(&message);
            break;
        }

        if(message.type == COMMIT_REQ){
            for(int i = 0; i < DISKSIZE; i++)           //release all locks held by this transaction
                lock_release(message.tid, i);
            send_response(message.client_sock, 1, NULL);
            continue;                                
        }

        if(message.blockno == TRANSF_BLOCK){            //high-level command from the client
            if(message.type == WRITE_REQ){

                char instruct[8];
                sscanf(message.buffer, "%7s", instruct);

                //for DE give other transactions time to finish using the relation first
                if(strcmp(instruct, "DE") == 0)
                    usleep(10000000);                   //10 second delay before deleting

                pthread_mutex_lock(&db_mutex);          //lock once for wait + execute

                //wait for first relation inside the lock
                if(strcmp(instruct, "IN") == 0 || strcmp(instruct, "SL") == 0 ||
                   strcmp(instruct, "PJ") == 0 || strcmp(instruct, "PR") == 0 ||
                   strcmp(instruct, "UN") == 0 || strcmp(instruct, "DF") == 0 ||
                   strcmp(instruct, "NJ") == 0 || strcmp(instruct, "UP") == 0 ||
                   strcmp(instruct, "RM") == 0 || strcmp(instruct, "DE") == 0){
                    char relname[MAXNAME];
                    sscanf(message.buffer + strlen(instruct) + 1, "%8s", relname);
                    int retries = 0;
                    while(!findname(relname) && retries < MAX_RETRIES){
                        struct timespec ts;
                        clock_gettime(CLOCK_REALTIME, &ts);
                        ts.tv_nsec += 200000000;        //200ms per retry
                        if(ts.tv_nsec >= 1000000000){ ts.tv_sec++; ts.tv_nsec -= 1000000000; }
                        pthread_cond_timedwait(&relation_cond, &db_mutex, &ts);
                        retries++;
                    }
                }

                //wait for second relation for two-relation commands
                if(strcmp(instruct, "NJ") == 0 || strcmp(instruct, "UN") == 0 ||
                   strcmp(instruct, "DF") == 0){
                    char relname2[MAXNAME];
                    sscanf(message.buffer + strlen(instruct) + 1, "%*s %8s", relname2);
                    int retries = 0;
                    while(!findname(relname2) && retries < MAX_RETRIES){
                        struct timespec ts;
                        clock_gettime(CLOCK_REALTIME, &ts);
                        ts.tv_nsec += 200000000;
                        if(ts.tv_nsec >= 1000000000){ ts.tv_sec++; ts.tv_nsec -= 1000000000; }
                        pthread_cond_timedwait(&relation_cond, &db_mutex, &ts);
                        retries++;
                    }
                }

                char result_buffer[BLKSIZE];
                memset(result_buffer, 0, BLKSIZE);
                execute_command(message.buffer, result_buffer); //execute while holding the lock

                //broadcast after commands that create or destroy a relation
                if(strcmp(instruct, "CR") == 0 || strcmp(instruct, "SL") == 0 ||
                   strcmp(instruct, "PJ") == 0 || strcmp(instruct, "UN") == 0 ||
                   strcmp(instruct, "DF") == 0 || strcmp(instruct, "NJ") == 0 ||
                   strcmp(instruct, "DE") == 0)
                    pthread_cond_broadcast(&relation_cond);

                pthread_mutex_unlock(&db_mutex);
                send_response(message.client_sock, 1, result_buffer);
            } 
            continue;                                      
        }

        if(message.type == READ_REQ){
            lock_acquire(message.tid, message.blockno, READ_LOCK);
            char blockbuffer[BLKSIZE];
            diskread(message.blockno, blockbuffer);
            send_response(message.client_sock, 1, blockbuffer);
        } 
        else if(message.type == WRITE_REQ){
            lock_acquire(message.tid, message.blockno, WRITE_LOCK);
            diskwrite(message.blockno, message.buffer);
            send_response(message.client_sock, 1, NULL);
        }
    }
    return NULL;                                                 
}

static void *receiver_thread(void *arg){
    int client_sock = (int)(intptr_t)arg;             
    request_t request;

    while(1){
        recv(client_sock, &request, sizeof(request), MSG_WAITALL);

        if(request.type == SHUTDOWN){
            send_response(client_sock, 1, NULL);

            pthread_mutex_lock(&shutdown_mutex);
            clients_done++;
            int done = (clients_done >= NUM_CLIENTS);
            pthread_mutex_unlock(&shutdown_mutex);

            if(done){                                   //last client - send poison pill to workers
                mq_msg_t finish;
                memset(&finish, 0, sizeof(finish));    
                finish.type = SHUTDOWN;
                queue_send(&finish);
            }
            break;                                    
        }

        mq_msg_t message;                              
        memset(&message, 0, sizeof(message));          
        message.type        = request.type;                  
        message.tid         = request.tid;                   
        message.blockno     = request.blockno;          
        message.client_sock = client_sock;           
        memcpy(message.buffer, request.buffer, BLKSIZE); 

        queue_send(&message);                          //never blocks
    }

    close(client_sock);
    return NULL;                                  
}

int main(int argc, char *argv[]){
    char *inputfile = argv[1];                    
   
    pthread_mutex_init(&shutdown_mutex, NULL);         
    pthread_mutex_init(&db_mutex, NULL);           
    pthread_cond_init(&relation_cond, NULL);         

    disksetup();                                      

    pthread_mutex_init(&lock_table_mutex, NULL);
    for(int i = 0; i < DISKSIZE; i++){
        lock_table[i].blockno       = i;                     
        lock_table[i].lock_mode     = FREE;
        lock_table[i].holder_count  = 0;
        lock_table[i].waiting       = NULL;
        pthread_cond_init(&lock_table[i].cond, NULL);
    }

    msg_queue.head  = 0;
    msg_queue.tail  = 0;
    msg_queue.count = 0;
    pthread_mutex_init(&msg_queue.mutex, NULL);
    pthread_cond_init(&msg_queue.not_empty, NULL);
   
    server_sock = socket(AF_INET, SOCK_STREAM, 0);
    if(server_sock < 0){ perror("socket"); exit(1); }

    int opt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));                   
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;               
    addr.sin_port        = htons(PORT);

    if(bind(server_sock, (struct sockaddr *)&addr, sizeof(addr)) < 0){ perror("bind"); exit(1); }

    listen(server_sock, 16);
    printf("Server: listening on port %d\n", PORT);
                           
    for(int i = 0; i < NUM_WORKERS; i++)
        pthread_create(&workers[i], NULL, worker_thread, NULL);

    for(int i = 1; i <= NUM_CLIENTS; i++){
        pid_t pid = fork();
        if(pid < 0){ perror("fork"); exit(1); } 
        
        else if(pid == 0){                              //child - become the client
            int fd = open(inputfile, O_RDONLY);
            dup2(fd, STDIN_FILENO);
            close(fd);

            char client_id[4];
            snprintf(client_id, sizeof(client_id), "%d", i);
            execl("./client", "client", client_id, NULL);
            perror("execl");
            exit(1);
        }
    }

    //accept exactly NUM_CLIENTS connections then wait separately for shutdowns
    struct sockaddr_in client_addr;
    socklen_t addr_len = sizeof(client_addr);
    int accepted = 0;
    while(accepted < NUM_CLIENTS){
        int client_sock = accept(server_sock, (struct sockaddr *)&client_addr, &addr_len);
        if(client_sock < 0){ perror("accept"); continue; }

        pthread_t tid;
        pthread_create(&tid, NULL, receiver_thread, (void *)(intptr_t)client_sock);
        pthread_detach(tid);
        accepted++;
    }

    //wait for all clients to finish
    while(1){
        pthread_mutex_lock(&shutdown_mutex);
        int done = (clients_done >= NUM_CLIENTS);
        pthread_mutex_unlock(&shutdown_mutex);
        if(done) break;
        usleep(10000);                                  //10ms sleep to avoid busy waiting
    }

    for(int i = 0; i < NUM_WORKERS; i++)
        pthread_join(workers[i], NULL);

    close(server_sock);
    printf("Server: shut down cleanly\n");
    return 0;                                      
}