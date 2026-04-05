#include <stdio.h>                  
#include <stdlib.h>                 
#include <string.h>                 
#include <unistd.h>              
#include <fcntl.h>  
#include <pthread.h>               
#include <mqueue.h>                 
#include <sys/types.h>             
#include <sys/wait.h>              
#include <sys/socket.h>         
#include <netinet/in.h>          
#include <arpa/inet.h>            
#include <time.h>        

#include "mydb.h"                    

#define READ_REQ 0                 
#define WRITE_REQ 1                 
#define COMMIT_REQ 2                 
#define SHUTDOWN 3                  

#define PORT 8080                   

#define FREE -1                     //not locked
#define READ_LOCK 0                 //shared lock
#define WRITE_LOCK 1                //exclusive lock

#define NUM_CLIENTS 4               //num of client processes to fork
#define NUM_WORKERS 8               //num of worker threads 
#define MQ_NAME "/msg_queue"      
#define MQ_MAXMSG 10                //max num of messages in queue

#define TRANSF_BLOCK (BLKSIZE - 1)  //holds command strings

#define MAX_RETRIES 10               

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

static lock_entry_t lock_table[DISKSIZE];   //who currently holds a lock on the block, who is waiting for it, and what mode it's in
static pthread_mutex_t lock_table_mutex;    //mutex that protects the entire lock table

static pthread_mutex_t db_mutex;            //for catalog and disk access across workers
static pthread_cond_t relation_cond;        //for workers to wake up when the relation is created

static mqd_t mq_fd;                         //file descriptor for message queue
static pthread_t workers[NUM_WORKERS];       
static int server_sock;                     //TCP listening socket

static int clients_done = 0;                //num of clients that sent SHUTDOWN 
static pthread_mutex_t shutdown_mutex;      //protects clients_done 

static void execute_command(char *command, char *resultbuffer){ 
    char instruct[8];                       //instruction e.g. "IN"

    sscanf(command, "%7s", instruct);       //get the token into instruct

    char *args = command + strlen(instruct);    //point past the instruction word to get the args
    while(*args == ' ')                         //skip spaces between instruction and arguments
        args++;                

    int pipefd[2];                          //pipe file descriptors
    int savestd = -1;                       //holds stdout fd while it's redirected
    if(strcmp(instruct, "PR") == 0){        //if print command
        pipe(pipefd);                       //create a pipe
        savestd = dup(STDOUT_FILENO);       //save stdout file descriptor
        dup2(pipefd[1], STDOUT_FILENO);     //redirect stdout to pipe's write end
        close(pipefd[1]);                
    }

    //all mydb functions read from stdin so we redirect stdin to point to the buffer 
    FILE *newbuffer = fmemopen((void *)args, strlen(args), "r"); //get the args string in FILE* for reading
    FILE *savestdin = stdin;                //save stdin before swapping it
    stdin = newbuffer;                      //redirect stdin so mydb.c reads from args

    if(strcmp(instruct, "CR") == 0)          
        create();
    else if(strcmp(instruct, "DE") == 0)     
        delete_func();
    else if(strcmp(instruct, "IN") == 0)    
        insert();
    else if(strcmp(instruct, "RM") == 0)   
        remove_func();
    else if(strcmp(instruct, "UP") == 0)    
        update();
    else if(strcmp(instruct, "PR") == 0)    
        print();
    else if(strcmp(instruct, "SL") == 0)    
        selection();
    else if(strcmp(instruct, "PJ") == 0)     
        projection();
    else if(strcmp(instruct, "UN") == 0)    
        union_func();
    else if(strcmp(instruct, "DF") == 0)    
        difference();
    else if(strcmp(instruct, "NJ") == 0)    
        naturaljoin();

    stdin = savestdin;                      //restore original stdin
    fclose(newbuffer);                      //free the buffer

    if(strcmp(instruct, "PR") == 0){        //collect the output that was written to the pipe
        fflush(stdout);                     //flush anything in stdout
        dup2(savestd, STDOUT_FILENO);       //redirect to the real stdout
        close(savestd);                    

        int n = read(pipefd[0], resultbuffer, BLKSIZE - 1); //read the output into resultbuffer
        if(n > 0) 
            resultbuffer[n] = '\0';         //\0 at the end of string

        close(pipefd[0]);                   
    }
}

static int holder_has_lock(lock_entry_t *entry, int tid){ 
    for(int i = 0; i < entry->holder_count; i++){             //iterate over all transactions that hold the lock
        if(entry->holders[i] == tid)                  
            return 1;                                       //if found return 1 - it holds the lock
    }
    return 0;                                           
}

static void holder_add(lock_entry_t *entry, int tid){     
    if(entry->holder_count < 10)                            
        entry->holders[entry->holder_count++] = tid;          //add tid to the list of lock holders
}

static void holder_remove(lock_entry_t *entry, int tid){  
    for(int i = 0; i < entry->holder_count; i++){           
        if(entry->holders[i] == tid){
            entry->holders[i] = entry->holders[--entry->holder_count]; //remove tid from list of lock holders
            return;                                       
        }
    }
}

static void enqueue_waiter(lock_entry_t *entry, int tid, int mode){ 
    lock_request_t *request = malloc(sizeof(lock_request_t)); //allocate a new waiter node

    request->tid = tid;           
    request->mode = mode;         
    request->next = NULL;                   //it's a new tail so next is NULL

    if(!entry->waiting){                    //if queue is empty this request becomes the head
        entry->waiting = request; 
        return; 
    }

    lock_request_t *tail = entry->waiting; 
    while(tail->next)                       //go to the last node
        tail = tail->next;
    tail->next = request;                   //attach the new node at the end of the queue
}

static lock_request_t *dequeue_waiter(lock_entry_t *entry){ 
    if(!entry->waiting)                     //queue is empty 
        return NULL;

    lock_request_t *request = entry->waiting; //start at the head node
    entry->waiting = request->next;         //go to the next waiter
    return request;                           
}

int lock_acquire(int tid, int blockno, int mode){
    pthread_mutex_lock(&lock_table_mutex);              //lock table mutex
    lock_entry_t *entry = &lock_table[blockno];         //get the lock entry for this block

    if(holder_has_lock(entry, tid)){                    //if tid already holds lock on this block
        if(mode == WRITE_LOCK && entry->lock_mode == READ_LOCK){ //needs also write lock
            while(entry->holder_count > 1){             //wait until tid is the only remaining holder
                enqueue_waiter(entry, tid, mode);       //enqueue the request
                pthread_cond_wait(&entry->cond, &lock_table_mutex); //sleep until other holders release
            }
            entry->lock_mode = WRITE_LOCK;             //set mode to exclusive
        }
        pthread_mutex_unlock(&lock_table_mutex);       //release the mutex 
        return 1;                                      
    }

    if(entry->lock_mode == FREE){                      //if block is unlocked 
        entry->lock_mode = mode;                       //set the lock mode 
        holder_add(entry, tid);                        //add tid to the holders list
        pthread_mutex_unlock(&lock_table_mutex);       //release mutex
        return 1;                                    
    }

    if(mode == READ_LOCK && entry->lock_mode == READ_LOCK && !entry->waiting){ //if shared lock and no lock
        holder_add(entry, tid);                        //add readers
        pthread_mutex_unlock(&lock_table_mutex);       //releasemutex
        return 1;                                     
    }

    enqueue_waiter(entry, tid, mode);                  //add tid to the wait queue
    while(1){                                         
        pthread_cond_wait(&entry->cond, &lock_table_mutex); //sleep until a holder releases the lock
        lock_request_t *front = entry->waiting;             //check who is at the front of the queue
        if(!front || front->tid != tid)                     //if it's not current worker need to wait
            continue;

        if((entry->lock_mode == FREE) || (mode == READ_LOCK && entry->lock_mode == READ_LOCK && !entry->waiting->next)){ //if block is now free or shared and no  writer is queued
            lock_request_t *granted = dequeue_waiter(entry);    //remove node from the queue
            free(granted);                                      //free waiter node's memory

            if(entry->lock_mode == FREE)                        //if block is free set the mode
                entry->lock_mode = mode;

            holder_add(entry, tid);                             //add tid to holders list
            pthread_mutex_unlock(&lock_table_mutex);            //release the mutex
            return 1;                                         
        }
    }
}

//done
void lock_release(int tid, int blockno){       
    pthread_mutex_lock(&lock_table_mutex);              //lock table mutex
    lock_entry_t *entry = &lock_table[blockno];         //lock entry for this block

    if(!holder_has_lock(entry, tid)){                   //if tid doesn't hold this lock then unlock and exit
        pthread_mutex_unlock(&lock_table_mutex); 
        return; 
    }

    holder_remove(entry, tid);                          //remove tid from the holders list
    if(entry->holder_count == 0)                        //if no holders remain the block is free
        entry->lock_mode = FREE;

    pthread_cond_broadcast(&entry->cond);               //wake up all waiters so they can recheck their condition
    pthread_mutex_unlock(&lock_table_mutex);            //release mutex
}

//done
static void send_response(int client_sock, int status, char *data){ //send response back to client
    response_t response;
    memset(&response, 0, sizeof(response));             //zero out the response
    response.status = status;                           //success/failure flag
    if(data)                                            //if not NULL
        strncpy(response.buffer, data, BLKSIZE - 1);    //copy data into reposnse buffer
    send(client_sock, &response, sizeof(response), 0);  //send response over TCP
}

static void *worker_thread(void *arg){    
    (void)arg;           
    mq_msg_t message;                                  //buffer to receive message from the queue

    while(1){
        int n = mq_receive(mq_fd, (char *)&message, sizeof(message), NULL); 
        if(n < 0){                                     
            perror("mq_receive"); 
            continue;                                  //try again 
        }

        if(message.type == SHUTDOWN){                  //shutdown message - exit
            mq_send(mq_fd, (char *)&message, sizeof(message), 0); //send the shutdown message to workers
            break;                                     //exit
        }

        if(message.type == COMMIT_REQ){
            for(int i = 0; i < DISKSIZE; i++)           //go through every block this transaction locked
                lock_release(message.tid, i);           //release lock on each block

            send_response(message.client_sock, 1, NULL); //send response that it was commited to the client
            continue;                                
        }

        if(message.blockno == TRANSF_BLOCK){            //for commands from the client
            if(message.type == WRITE_REQ){
                pthread_mutex_lock(&db_mutex);          //lock disk access across workers

                char instruct[8];
                sscanf(message.buffer, "%7s", instruct); //get instruction code from the command string

                if(strcmp(instruct, "IN") == 0 || strcmp(instruct, "SL") == 0 || strcmp(instruct, "PJ") == 0 || strcmp(instruct, "PR") == 0 || strcmp(instruct, "UN") == 0 || strcmp(instruct, "DF") == 0 || strcmp(instruct, "NJ") == 0 || strcmp(instruct, "UP") == 0 || strcmp(instruct, "RM") == 0 || strcmp(instruct, "DE") == 0){
                    char relname[MAXNAME];
                    sscanf(message.buffer + strlen(instruct) + 1, "%8s", relname); //relation name is after instruction

                    while(!findname(relname))                           //keep waiting until relation exists
                        pthread_cond_wait(&relation_cond, &db_mutex);   //sleep until CR broadcast wakes the worker up
                }

                char result_buffer[BLKSIZE];
                memset(result_buffer, 0, BLKSIZE);              //zero out the buffer
                execute_command(message.buffer, result_buffer); //execute the command

                sscanf(message.buffer, "%7s", instruct);        //get the next instruction
                if(strcmp(instruct, "CR") == 0 || strcmp(instruct, "SL") == 0 || strcmp(instruct, "PJ") == 0 || strcmp(instruct, "UN") == 0 || strcmp(instruct, "DF") == 0 || strcmp(instruct, "NJ") == 0){
                    pthread_cond_broadcast(&relation_cond);     //wake up any threads waiting for this new relation
                }
                pthread_mutex_unlock(&db_mutex);                //unlock the disk
                send_response(message.client_sock, 1, result_buffer); //send the command back to client
            } 
            continue;                                      
        }

        if(message.type == READ_REQ){
            lock_acquire(message.tid, message.blockno, READ_LOCK);  //shared read lock on this block
            char blockbuffer[BLKSIZE];
            diskread(message.blockno, blockbuffer);                 //read the block from disk into the buffer
            send_response(message.client_sock, 1, blockbuffer);     //send block data back to client
        } 
        else if(message.type == WRITE_REQ){
            lock_acquire(message.tid, message.blockno, WRITE_LOCK); //exclusive write lock on this block
            diskwrite(message.blockno, message.buffer);             //write client's buffer to disk
            send_response(message.client_sock, 1, NULL);            //send response to client
        }
    }
    return NULL;                                                 
}

static void *receiver_thread(void *arg){                //receives requests from one client and forwards them
    int client_sock = (int)(intptr_t)arg;             
    request_t request;

    while(1){
        recv(client_sock, &request, sizeof(request), MSG_WAITALL); //receive request

        if(request.type == SHUTDOWN){
            send_response(client_sock, 1, NULL);        //send response to client about shutdown message

            pthread_mutex_lock(&shutdown_mutex);        //lock
            clients_done++;                             //increment count of finished clients
            int done = (clients_done >= NUM_CLIENTS);   //check if every client has shut down
            pthread_mutex_unlock(&shutdown_mutex);      //unlock

            if(done){                                   //if all client are done
                mq_msg_t finish;
                memset(&finish, 0, sizeof(finish));    
                finish.type = SHUTDOWN;                 //shutdown 
                mq_send(mq_fd, (char *)&finish, sizeof(finish), 0); //send to the queue for workers to see
            }
            break;                                    
        }

        mq_msg_t message;                              
        memset(&message, 0, sizeof(message));          
        message.type = request.type;                  
        message.tid = request.tid;                   
        message.blockno = request.blockno;          
        message.client_sock = client_sock;           
        memcpy(message.buffer, request.buffer, BLKSIZE); 

        if(mq_send(mq_fd, (char *)&message, sizeof(message), 0) < 0) //enqueue the message for the worker
            perror("mq_send");                 
    }

    close(client_sock);                                //close the connection 
    return NULL;                                  
}

int main(int argc, char *argv[]){
    char *inputfile = argv[1];                    
   
    pthread_mutex_init(&shutdown_mutex, NULL);         
    pthread_mutex_init(&db_mutex, NULL);           
    pthread_cond_init(&relation_cond, NULL);         

    disksetup();                                      

    pthread_mutex_init(&lock_table_mutex, NULL);       //initialise the lock table mutex
    for (int i = 0; i < DISKSIZE; i++){                //go over every disk block
        lock_table[i].blockno = i;                     
        lock_table[i].lock_mode = FREE;                //all blocks start unlocked
        lock_table[i].holder_count = 0;                //no holders yet
        lock_table[i].waiting = NULL;                  //empty wait queue
        pthread_cond_init(&lock_table[i].cond, NULL);  //initialise condition variable
    }
   
    mq_unlink(MQ_NAME);                                //zero out the message queue

    struct mq_attr attr;
    memset(&attr, 0, sizeof(attr));                    //zero out the attr
    attr.mq_maxmsg = MQ_MAXMSG;                       
    attr.mq_msgsize = sizeof(mq_msg_t);             

    mq_fd = mq_open(MQ_NAME, O_CREAT | O_RDWR, 0666, &attr); //create message queue
    if(mq_fd == -1){                            
        perror("mq_open"); 
        exit(1);                                       
    }
    
    server_sock = socket(AF_INET, SOCK_STREAM, 0);      //create TCP socket
    if(server_sock < 0){                               
        perror("socket"); 
        exit(1);                                      
    }

    int opt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)); // Allow quick port reuse after restart

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));                   
    addr.sin_family = AF_INET;                         //IPv4
    addr.sin_addr.s_addr = INADDR_ANY;               
    addr.sin_port = htons(PORT);                       //convert to network byte order

    if(bind(server_sock, (struct sockaddr *)&addr, sizeof(addr)) < 0){ //bind the socket to the address
        perror("bind");   
        exit(1);                                   
    }

    listen(server_sock, 16);   
                           
    for(int i = 0; i < NUM_WORKERS; i++){               //create workers
        if(pthread_create(&workers[i], NULL, worker_thread, NULL) != 0){
            perror("pthread_create worker"); 
            exit(1);                                  
        }
    }

    for (int i = 1; i <= NUM_CLIENTS; i++){
        pid_t pid = fork();                             //fork child process
        if(pid < 0){
            perror("fork"); 
            exit(1);                                   
        } 
        
        else if(pid == 0){                              //for child process
            int fd = open(inputfile, O_RDONLY);         //open the input file for reading

            dup2(fd, STDIN_FILENO);                     //redirect stdin so the client reads from the file
            close(fd);                                  //close original fd now that it is duplicated

            char client_id[4];
            snprintf(client_id, sizeof(client_id), "%d", i); //convert client id from int to string

            execl("./client", "client", client_id, NULL);  //execute the client
            perror("execl");                            
            exit(1);
        }
    }

    while(1){                                          //main thread accepts client TCP connections
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);
        int client_sock = accept(server_sock, (struct sockaddr *)&client_addr, &addr_len); //accept client connection
        
        if(client_sock < 0){
            perror("accept"); 
            continue;                                 
        }

        pthread_t tid;
        pthread_create(&tid, NULL, receiver_thread, (void *)(intptr_t)client_sock); //cast socket directly
        pthread_detach(tid);

        pthread_mutex_lock(&shutdown_mutex);
        int done = (clients_done >= NUM_CLIENTS);       //check if all clients finished
        pthread_mutex_unlock(&shutdown_mutex);
        if(done) 
            break;                                    
    }

    for(int i = 0; i < NUM_WORKERS; i++)                //join all workers
        pthread_join(workers[i], NULL);

    mq_close(mq_fd);                        
    mq_unlink(MQ_NAME);                             
    close(server_sock);                              
    return 0;                                      
}