#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define READ_REQ 0
#define WRITE_REQ 1
#define COMMIT_REQ 2
#define SHUTDOWN 3

#define BLKSIZE 256                             //size of a disk block in bytes
#define DISKSIZE 256                            //total number of disk blocks

#define SERVER "127.0.0.1"                      //for local connection
#define PORT 9538

#define MAX_LINES 200                           //max lines to read from stdin
#define MAX_LINE_LEN 500                        //max chars per line

#define TRANSF_BLOCK (BLKSIZE - 1)              //designate the last block of the disk for sending commands to server

typedef struct{
    int type;                                   //request type: READ_REQ, WRITE_REQ, etc.
    int tid;                                    //transaction identifier
    int blockno;                                //disk block number
    char buffer[BLKSIZE];                       //data buffer for read/write operations
} request_t;

typedef struct{
    int status;                                 //1 = success, 0 = failure
    char buffer[BLKSIZE];                       //returned data for read operations
} response_t;

typedef struct{
    int active;                                 //1 if transaction is currently running
    int tid;                                    //id of active transaction
    int max_block_locked;                       //max block number locked in this transaction
    int restart;                                //set to 1 when a lock-order violation occurs
} transaction;
 
typedef struct{                                 //stores location of transactions in the input file
    int start_line;                             //index of first command line
    int end_line;                               //index of commit line
    int tid;                                    //transaction id 
} transaction_info;

static int sock_fd = -1;                        //socket initialised to -1 - in the beginning not connected
static int client_id;                           //client id

static transaction curr_transaction;            
static char input[MAX_LINES][MAX_LINE_LEN];     //all input stored in this buffer
static int line = 0;                            //number of lines read

static transaction_info transactions[20];       //array of this client's transactions, max 20 transaction
static int num_transactions = 0;                //num of transactions 

static void connect_to_server(void){
    sock_fd = socket(AF_INET, SOCK_STREAM, 0);  //create TCP socket - IPv4
    if(sock_fd < 0){                            //if fail print error and exit
        perror("socket"); 
        exit(1); 
    }

    struct sockaddr_in addr;                    //holds server address
    memset(&addr, 0, sizeof(addr));             //zero out the struct
    addr.sin_family = AF_INET;                  //for IPv4
    addr.sin_port = htons(PORT);                //convert port to network byte order
    inet_pton(AF_INET, SERVER, &addr.sin_addr); //convert IP to binary

    if(connect(sock_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0){ //connect to server
        perror("connect");                      //if not successfull print error and exit                      
        exit(1);
    }
}

static response_t send_request(request_t *request){
    response_t response;
    memset(&response, 0, sizeof(response));     //zero out response 

    int sent = send(sock_fd, request, sizeof(*request), 0); //send the request

    if(sent != (int)sizeof(*request)){          //if not all bytes sent - failure
        printf("Send failed from client with id %d \n", client_id);
        response.status = 0;
        return response;
    }

    int n = recv(sock_fd, &response, sizeof(response), MSG_WAITALL); //block until all bytes arrive
    if(n != (int)sizeof(response)){
        printf("Receive failed from client with id %d \n", client_id);
        response.status = 0;
    }
    return response;
}

int Read(int tid, int blockno, char *buffer){
    if(blockno < curr_transaction.max_block_locked){    //if trying to lock a block with lower number than the max block already locked it's a violation
        printf("Client %d T%d: order violation reading block %d\n", client_id, tid, blockno);
        curr_transaction.restart = 1;                   //mark as need to restart acquisition sequence
        return 0;
    }

    request_t request;
    memset(&request, 0, sizeof(request));               //zero out request
    request.type = READ_REQ;                            
    request.tid = tid;  
    request.blockno = blockno;

    response_t response = send_request(&request);       //send the request to server
    if(response.status > 0){                            //if successfull 
        memcpy(buffer, response.buffer, BLKSIZE);       //copy block data into client's buffer
        if(blockno > curr_transaction.max_block_locked) //if block num > than max block locked
            curr_transaction.max_block_locked = blockno; //update max_block_locked as the current block 
    }
    return response.status;                             //1 - success, 0 - failure
}

int Write(int tid, int blockno, char *buffer){  
    if(blockno < curr_transaction.max_block_locked){    //if trying to lock a block with lower number than the max block already locked it's a violation
        printf("Client %d T%d: order violation writing block %d\n", client_id, tid, blockno);
        curr_transaction.restart = 1;                   //mark as need to restart acquisition sequence
        return 0;
    }

    request_t request;
    memset(&request, 0, sizeof(request));               //zero out request
    request.type = WRITE_REQ;
    request.tid = tid;
    request.blockno = blockno;

    memcpy(request.buffer, buffer, BLKSIZE);            //copy the data to send into request buffer

    response_t response = send_request(&request);       //send to server and wait for response  
    if(response.status && blockno > curr_transaction.max_block_locked) //if write successful and block num > than max block locked
        curr_transaction.max_block_locked = blockno;    //update max_block_locked as the current block 
    return response.status;                             //1 - success, 0 - failure
}

void Commit(int tid){                                   //send commit to server to release all locks                
    request_t request;
    memset(&request, 0, sizeof(request));               //zero out request
    request.type = COMMIT_REQ;
    request.tid = tid;
    send_request(&request);                             //send the commit message to server
}

static void transaction_reset(int tid){     
    curr_transaction.active = 1;                        //mark transaction as active
    curr_transaction.tid = tid;                         
    curr_transaction.max_block_locked = -1;             //no blocks locked yet
    curr_transaction.restart = 0;                       //clear the restart flag
}

static void read_input(void){
    while(line < MAX_LINES && fgets(input[line], MAX_LINE_LEN, stdin)){ //read all the lines from the input
        int length = strlen(input[line]);               //get the length of the line

        if(length > 0 && input[line][length - 1] == '\n') //remove newline after last word
            input[line][length - 1] = '\0';             //mark the end of the line

        line++;
    }
}

static void curr_client_transactions(void){
    char cnumber = (char)('0' + client_id);             //convert int to ASCII number for this client to compare to token
 
    int i = 0;                                          //index for moving through the line
    while(i < line){
        char token1[32];
        char token2[32];
        token1[0] = token2[0] = '\0';                   //zero out the buffers
 
        if(sscanf(input[i], "%s", token1) != 1){        //get the first token - T client id
            i++; 
            continue; 
        }

        if(token1[0] != 'T' || token1[1] != cnumber || token1[2] < '0' || token1[2] > '9'){ //must start with T and second token is the client number, third is tid
            i++; 
            continue;                                   //not a transaction token
        }
        
        char *p = token1;
        p++;
        int tid = atoi(p);                              //convert the number of client after T into int
 
        int start = i;                                  //index where this transaction starts - header
        i++;                                            //move past header
 
        while(i < line){
            char currtoken1[32];                        //buffer for the token on this line
            char currtoken2[32];
            currtoken1[0] = currtoken2[0] = '\0';       //zero out the buffer

            sscanf(input[i], "%s %s", currtoken1, currtoken2); //scan the first two token of the line
 
            if(strcmp(currtoken1, token1) == 0 && strcmp(currtoken2, "C") == 0){ //if first token matches (eg. T12) and is followed by C - commit
                transactions[num_transactions].tid = tid;  //store transaction id, first line index, last line index
                transactions[num_transactions].start_line = start;
                transactions[num_transactions].end_line = i;
                num_transactions++;                     //increase num of transactions in array
                    
                i++;                                    //move past commit line
                break;
            }
            i++;                                        //skip the empty line
        }
    }
}

static int send_command(int tid, const char *command){
    char buffer[BLKSIZE];                               //allocate buffer
    memset(buffer, 0, BLKSIZE);                         //zero it out
    strncpy(buffer, command, BLKSIZE - 1);              //copy command string into buffer
    return Write(tid, TRANSF_BLOCK, buffer);            //send to server via Write() on designated command block
}
 
static void send_transaction(transaction_info *transact){
    for(int attempt = 0; attempt < 5; attempt++){       //run loop 5 times for lock-order violations 
 
        transaction_reset(transact->tid);               //reset the transaction
 
        int i = transact->start_line;                   //start at first command of transaction
        int end = transact->end_line;                   //stop when commit line
 
        while(i <= end && !curr_transaction.restart){   //go through each line until commit line or violation
            char *currline = input[i];                  //pointer to current line in input               
 
            if(currline[0] == '\0'){                    //if line empty skip                 
                i++; 
                continue; 
            }    
 
            char transaction_token[10];                 //buffer for transaction token
            char command[10];                           //buffer for the command                   

            if(sscanf(currline, "%s %s", transaction_token, command) < 2){ 
                i++; 
                continue;                               //if the line does not have two tokens skip it 
            }
 
            if(strcmp(command, "C") == 0){              //if second token is "C" then commit command 
                Commit(transact->tid);                  //send COMMIT_REQ to server so it releases all locks      
                return;                                 //transaction completed - exit function 
            }
 
            if(strcmp(command, "CR") == 0){             //if second token is CR - create-relation command 
                char relname[10];                       //buffer for relation name                
                int numattributes = 0;
                int keysize = 0;           

                sscanf(currline, "%*s %*s %31s %d %d", relname, &numattributes, &keysize); //read relation name, num of attributes and key size
 
                char full_command[BLKSIZE];             //full multiple line command
                memset(full_command, 0, sizeof(full_command));    
                
                int offset = snprintf(full_command, BLKSIZE, "CR %s %d %d", relname, numattributes, keysize);//write header line into buffer, save offset
                    
                for(int j = 0; j < numattributes; j++){     //for each attribute 
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]); //move to offset in buffer and write \n + the attribute line into buffer
                }
 
                send_command(transact->tid, full_command);   //send the command to the server
                i += 1 + numattributes;                      //move past header line and attr lines
                continue;                                    //continue with next command      
            }
 
            if (strcmp(command, "IN") == 0) {           //insert command                          
                char relname[10];                       
                int num_rows = 0;                       //number of rows to insert
                
                sscanf(currline, "%*s %*s %31s %d", relname, &num_rows);  //read relname and number of rows 
                       
                char full_command[BLKSIZE];             //full multiple line command
                memset(full_command, 0, sizeof(full_command));
               
                int offset = snprintf(full_command, BLKSIZE, "IN %s %d", relname, num_rows); //write header line into buffer, save offset

                for(int j = 0; j < num_rows; j++){
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]); //move to offset in buffer and write \n + the attribute line into buffer
                }

                send_command(transact->tid, full_command);  //send the command to the server
                i += 1 + num_rows;                          //move past header line and attr lines
                continue;                                   //continue with next command      
            }

            if(strcmp(command, "UP") == 0){             //update command
                char relname[10];
                int num_rows = 0;
                sscanf(currline, "%*s %*s %s %d", relname, &num_rows);
 
                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                
                int offset = snprintf(full_command, BLKSIZE, "UP %s %d", relname, num_rows);
 
                for(int j = 0; j < num_rows; j++)     
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]);  //move to offset in buffer and write \n + the attribute line into buffer
 
                send_command(transact->tid, full_command);  //send the command to the server
                i += 1 + num_rows;                          //move past header line and attr lines
                continue;
            }
 
            if(strcmp(command, "RM") == 0){             //remove command
                char relname[10];
                int num_keys = 0;
                sscanf(currline, "%*s %*s %s %d", relname, &num_keys);
 
                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                int offset = snprintf(full_command, BLKSIZE, "RM %s %d", relname, num_keys);
 
                for(int j = 0; j < num_keys; j++)      
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]);
 
                send_command(transact->tid, full_command);
                i += 1 + num_keys;                     
                continue;
            }

            if(strcmp(command, "PJ") == 0){
                char relname[10];
                char resultname[10];
                int num_attrs = 0;
                sscanf(currline, "%*s %*s %s %s %d", relname, resultname, &num_attrs);

                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                int offset = snprintf(full_command, BLKSIZE, "PJ %s %s %d", relname, resultname, num_attrs);

                for(int j = 0; j < num_attrs; j++)
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]);

                send_command(transact->tid, full_command);
                i += 1 + num_attrs;
                continue;
            }

            if(strcmp(command, "NJ") == 0){
                char relation1[10];
                char relation2[10];
                char resultname[10];
                int num_attrs = 0;
                sscanf(currline, "%*s %*s %s %s %s %d", relation1, relation2, resultname, &num_attrs);

                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                int offset = snprintf(full_command, BLKSIZE, "NJ %s %s %s %d", relation1, relation2, resultname, num_attrs);

                for(int j = 0; j < num_attrs; j++)
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]);

                send_command(transact->tid, full_command);
                i += 1 + num_attrs;
                continue;
            }
            
            if(strcmp(command, "SL") == 0){
                char relname[10];
                char resultname[10];
                int num_conds = 0;
                sscanf(currline, "%*s %*s %s %s %d", relname, resultname, &num_conds);

                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                int offset = snprintf(full_command, BLKSIZE, "SL %s %s %d", relname, resultname, num_conds);

                for(int j = 0; j < num_conds; j++)
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]);

                send_command(transact->tid, full_command);
                i += 1 + num_conds;
                continue;
            }

            if(strcmp(command, "UN") == 0 || strcmp(command, "DF") == 0){
                char relation1[10];
                char relation2[10];
                char resultname[10];
                sscanf(currline, "%*s %*s %s %s %s", relation1, relation2, resultname);

                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                snprintf(full_command, BLKSIZE, "%s %s %s %s", command, relation1, relation2, resultname);

                send_command(transact->tid, full_command);
                i++;
                continue;
            }
    
            if(strcmp(command, "DE") == 0 || strcmp(command, "PR") == 0){
                char *ptrindex = currline;                      //pointer starting at the beginning of line

                while(*ptrindex && *ptrindex != ' ') 
                    ptrindex++;                             //skip transaction token eg. T12  
                while(*ptrindex == ' ')          
                    ptrindex++;                             //skip spaces between token and command
 
                send_command(transact->tid, ptrindex);      //send the command, without T12 to server
                i++;                                        //go to the next line 
                continue;                                   //go to the next command  
            }
 
            i++;                                            //if unrecognised command skip the line  
        }
 
        if (curr_transaction.restart) {                     //if lock-order violation is detected 
            Commit(transact->tid);                          //release all locks the server acquired so far
            continue;                                       //go back to top and try again     
        }
        break;                                              //completed without a restart 
    }
}


int main(int argc, char *argv[]){
    client_id = atoi(argv[1]);                  //client id is first argument - convert to int

    read_input();                               //read all lines from stdin into memory
    curr_client_transactions();                 //find which lines belong to this client
    connect_to_server();                        //open TCP connection to the serve

    printf("Client %d connected. %d transactions to execute.\n", client_id, num_transactions);

    for(int i = 0; i < num_transactions; i++){
        printf("Client %d executing T%d\n", client_id, transactions[i].tid);
        send_transaction(&transactions[i]);     //execute the transactions for this client
    }

    request_t shutdown_req;                     //create shutdown request
    memset(&shutdown_req, 0, sizeof(shutdown_req)); //zero it out
    shutdown_req.type = SHUTDOWN;               //type is SHUTDOWN
    shutdown_req.tid = client_id;

    response_t response;
    int n = send(sock_fd, &shutdown_req, sizeof(shutdown_req), 0); //send shutdown message

    if(n == (int)sizeof(shutdown_req))
        recv(sock_fd, &response, sizeof(response), MSG_WAITALL); //receive response from server for shutdown

    close(sock_fd);                              //close TCP connection           
    return 0;
}
