#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#define READ_REQ   0
#define WRITE_REQ  1
#define COMMIT_REQ 2
#define SHUTDOWN   3

#define BLKSIZE  256
#define DISKSIZE 256

#define SERVER "127.0.0.1"
#define PORT   9538

#define MAX_LINES    200
#define MAX_LINE_LEN 500

#define TRANSF_BLOCK (BLKSIZE - 1)

typedef struct{
    int  type;
    int  tid;
    int  blockno;
    char buffer[BLKSIZE];
} request_t;

typedef struct{
    int  status;
    char buffer[BLKSIZE];
} response_t;

typedef struct{
    int active;
    int tid;
    int max_block_locked;
    int restart;
} transaction_t;

typedef struct{
    int start_line;
    int end_line;
    int tid;
} transaction_info_t;

static int sock_fd = -1;
static int client_id;

static transaction_t      curr_transaction;
static char               input[MAX_LINES][MAX_LINE_LEN];
static int                num_lines = 0;

static transaction_info_t transactions[20];
static int                num_transactions = 0;

static void connect_to_server(void){
    sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if(sock_fd < 0){ perror("socket"); exit(1); }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(PORT);
    inet_pton(AF_INET, SERVER, &addr.sin_addr);

    if(connect(sock_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0){
        perror("connect"); exit(1);
    }
}

static response_t send_request(request_t *request){
    response_t response;
    memset(&response, 0, sizeof(response));
    int sent = send(sock_fd, request, sizeof(*request), 0);
    if(sent != (int)sizeof(*request)){ response.status = 0; return response; }
    int n = recv(sock_fd, &response, sizeof(response), MSG_WAITALL);
    if(n != (int)sizeof(response)) response.status = 0;
    return response;
}

int Read(int tid, int blockno, char *buffer){
    if(blockno < curr_transaction.max_block_locked){
        curr_transaction.restart = 1;
        return 0;
    }
    request_t request;
    memset(&request, 0, sizeof(request));
    request.type = READ_REQ; request.tid = tid; request.blockno = blockno;
    response_t response = send_request(&request);
    if(response.status > 0){
        memcpy(buffer, response.buffer, BLKSIZE);
        if(blockno > curr_transaction.max_block_locked)
            curr_transaction.max_block_locked = blockno;
    }
    return response.status;
}

int Write(int tid, int blockno, char *buffer){
    if(blockno < curr_transaction.max_block_locked){
        curr_transaction.restart = 1;
        return 0;
    }
    request_t request;
    memset(&request, 0, sizeof(request));
    request.type = WRITE_REQ; request.tid = tid; request.blockno = blockno;
    memcpy(request.buffer, buffer, BLKSIZE);
    response_t response = send_request(&request);
    if(response.status && blockno > curr_transaction.max_block_locked)
        curr_transaction.max_block_locked = blockno;
    return response.status;
}

void Commit(int tid){
    request_t request;
    memset(&request, 0, sizeof(request));
    request.type = COMMIT_REQ; request.tid = tid;
    send_request(&request);
}

static void transaction_reset(int tid){
    curr_transaction.active           = 1;
    curr_transaction.tid              = tid;
    curr_transaction.max_block_locked = -1;
    curr_transaction.restart          = 0;
}

static void read_input(void){
    while(num_lines < MAX_LINES && fgets(input[num_lines], MAX_LINE_LEN, stdin)){
        int length = strlen(input[num_lines]);
        if(length > 0 && input[num_lines][length - 1] == '\n')
            input[num_lines][length - 1] = '\0';
        num_lines++;
    }
}

static void curr_client_transactions(void){
    char cnumber = (char)('0' + client_id);
    int i = 0;
    while(i < num_lines){
        char token1[32];
        token1[0] = '\0';
        if(sscanf(input[i], "%s", token1) != 1){ i++; continue; }
        if(token1[0] != 'T' || token1[1] != cnumber || token1[2] < '0' || token1[2] > '9'){ i++; continue; }
        int tid = atoi(token1 + 1);
        int start = i;
        i++;
        while(i < num_lines){
            char currtoken1[32], currtoken2[32];
            currtoken1[0] = currtoken2[0] = '\0';
            sscanf(input[i], "%s %s", currtoken1, currtoken2);
            if(strcmp(currtoken1, token1) == 0 && strcmp(currtoken2, "C") == 0){
                transactions[num_transactions].tid        = tid;
                transactions[num_transactions].start_line = start;
                transactions[num_transactions].end_line   = i;
                num_transactions++;
                i++; break;
            }
            i++;
        }
    }
}

static response_t send_command_full(int tid, const char *command){
    request_t request;
    memset(&request, 0, sizeof(request));
    request.type    = WRITE_REQ;
    request.tid     = tid;
    request.blockno = TRANSF_BLOCK;
    strncpy(request.buffer, command, BLKSIZE - 1);

    if(TRANSF_BLOCK < curr_transaction.max_block_locked){
        response_t r; memset(&r, 0, sizeof(r));
        curr_transaction.restart = 1;
        return r;
    }
    if(TRANSF_BLOCK > curr_transaction.max_block_locked)
        curr_transaction.max_block_locked = TRANSF_BLOCK;

    return send_request(&request);
}

static void send_transaction(transaction_info_t *transact){
    for(int attempt = 0; attempt < 5; attempt++){
        transaction_reset(transact->tid);

        int i   = transact->start_line;
        int end = transact->end_line;

        while(i <= end && !curr_transaction.restart){
            char *currline = input[i];
            if(currline[0] == '\0'){ i++; continue; }

            char transaction_token[10], command[10];
            if(sscanf(currline, "%s %s", transaction_token, command) < 2){ i++; continue; }

            if(strcmp(command, "C") == 0){
                Commit(transact->tid);
                return;
            }

if(strcmp(command, "CR") == 0){
    char relname[10]; int numattributes = 0, keysize = 0;
    sscanf(currline, "%*s %*s %s %d %d", relname, &numattributes, &keysize);

    //send CR header first
    char full_command[BLKSIZE];
    memset(full_command, 0, sizeof(full_command));
    snprintf(full_command, BLKSIZE, "CR %s %d %d", relname, numattributes, keysize);
    for(int j = 0; j < numattributes; j++)
        snprintf(full_command + strlen(full_command), BLKSIZE - strlen(full_command), "\n%s", input[i + 1 + j]);
    send_command_full(transact->tid, full_command);
    i += 1 + numattributes;
    continue;
}

if(strcmp(command, "IN") == 0){
    char relname[10]; int num_rows = 0;
    sscanf(currline, "%*s %*s %s %d", relname, &num_rows);

    //send one tuple at a time to avoid overflowing BLKSIZE
    for(int j = 0; j < num_rows; j++){
        char full_command[BLKSIZE];
        memset(full_command, 0, sizeof(full_command));
        snprintf(full_command, BLKSIZE, "IN %s 1\n%s", relname, input[i + 1 + j]);
        send_command_full(transact->tid, full_command);
    }
    i += 1 + num_rows;
    continue;
}

if(strcmp(command, "UP") == 0){
    char relname[10]; int num_rows = 0;
    sscanf(currline, "%*s %*s %s %d", relname, &num_rows);
    for(int j = 0; j < num_rows; j++){
        //count tokens on this data line
        char linecopy[MAX_LINE_LEN];
        strncpy(linecopy, input[i + 1 + j], MAX_LINE_LEN - 1);
        int tokencount = 0;
        char *tok = strtok(linecopy, " \t");
        while(tok){ tokencount++; tok = strtok(NULL, " \t"); }

        char full_command[BLKSIZE];
        memset(full_command, 0, sizeof(full_command));
        snprintf(full_command, BLKSIZE, "UP %s 1 %d %s", relname, tokencount, input[i + 1 + j]);
        send_command_full(transact->tid, full_command);
    }
    i += 1 + num_rows;
    continue;
}

if(strcmp(command, "RM") == 0){
    char relname[10]; int num_keys = 0;
    sscanf(currline, "%*s %*s %s %d", relname, &num_keys);

    //send one key at a time
    for(int j = 0; j < num_keys; j++){
        char full_command[BLKSIZE];
        memset(full_command, 0, sizeof(full_command));
        snprintf(full_command, BLKSIZE, "RM %s 1\n%s", relname, input[i + 1 + j]);
        send_command_full(transact->tid, full_command);
    }
    i += 1 + num_keys;
    continue;
}
            if(strcmp(command, "PJ") == 0){
                char relname[10], resultname[10]; int num_attrs = 0;
                sscanf(currline, "%*s %*s %s %s %d", relname, resultname, &num_attrs);
                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                int offset = snprintf(full_command, BLKSIZE, "PJ %s %s %d", relname, resultname, num_attrs);
                for(int j = 0; j < num_attrs; j++)
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]);
                send_command_full(transact->tid, full_command);
                i += 1 + num_attrs;
                continue;
            }

            if(strcmp(command, "SL") == 0){
                char relname[10], resultname[10]; int num_conds = 0;
                sscanf(currline, "%*s %*s %s %s %d", relname, resultname, &num_conds);
                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                int offset = snprintf(full_command, BLKSIZE, "SL %s %s %d", relname, resultname, num_conds);
                for(int j = 0; j < num_conds; j++)
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]);
                send_command_full(transact->tid, full_command);
                i += 1 + num_conds;
                continue;
            }

            if(strcmp(command, "NJ") == 0){
                char rel1[10], rel2[10], resultname[10]; int num_attrs = 0;
                sscanf(currline, "%*s %*s %s %s %s %d", rel1, rel2, resultname, &num_attrs);
                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                int offset = snprintf(full_command, BLKSIZE, "NJ %s %s %s %d", rel1, rel2, resultname, num_attrs);
                for(int j = 0; j < num_attrs; j++)
                    offset += snprintf(full_command + offset, BLKSIZE - offset, "\n%s", input[i + 1 + j]);
                send_command_full(transact->tid, full_command);
                i += 1 + num_attrs;
                continue;
            }

            if(strcmp(command, "UN") == 0 || strcmp(command, "DF") == 0){
                char rel1[10], rel2[10], resultname[10];
                sscanf(currline, "%*s %*s %s %s %s", rel1, rel2, resultname);
                char full_command[BLKSIZE];
                memset(full_command, 0, sizeof(full_command));
                snprintf(full_command, BLKSIZE, "%s %s %s %s", command, rel1, rel2, resultname);
                send_command_full(transact->tid, full_command);
                i++;
                continue;
            }

            if(strcmp(command, "PR") == 0){
                char *ptrindex = currline;
                while(*ptrindex && *ptrindex != ' ') ptrindex++;
                while(*ptrindex == ' ') ptrindex++;
                response_t response = send_command_full(transact->tid, ptrindex);
                if(response.status && response.buffer[0] != '\0')
                    printf("%s", response.buffer);
                i++;
                continue;
            }

            if(strcmp(command, "DE") == 0){
                char *ptrindex = currline;
                while(*ptrindex && *ptrindex != ' ') ptrindex++;
                while(*ptrindex == ' ') ptrindex++;
                send_command_full(transact->tid, ptrindex);
                i++;
                continue;
            }

            i++;
        }

        if(curr_transaction.restart){
            Commit(transact->tid);
            continue;
        }
        break;
    }
}

int main(int argc, char *argv[]){
    client_id = atoi(argv[1]);

    read_input();
    curr_client_transactions();
    connect_to_server();

    printf("Client %d connected. %d transactions to execute.\n", client_id, num_transactions);

    for(int i = 0; i < num_transactions; i++){
        printf("Client %d executing T%d\n", client_id, transactions[i].tid);
        send_transaction(&transactions[i]);
    }

    request_t shutdown_req;
    memset(&shutdown_req, 0, sizeof(shutdown_req));
    shutdown_req.type = SHUTDOWN;
    shutdown_req.tid  = client_id;

    response_t response;
    int n = send(sock_fd, &shutdown_req, sizeof(shutdown_req), 0);
    if(n == (int)sizeof(shutdown_req))
        recv(sock_fd, &response, sizeof(response), MSG_WAITALL);

    close(sock_fd);
    return 0;
}
