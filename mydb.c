/**
 * mydb.c
 *
 * CPSC-375 ASSIGNMENT 5
 * Aleksandra Postolov, Liu Restrepo Sanabria
 * 2026-03-27
 *
 * This program implements a relational database management system (DBMS) 
 * that supports base and derived relations through a simulated disk 
 * environment. The system provides complete DDL and DML functionality 
 * including relation creation, deletion, insertion, removal, update, 
 * and printing, as well as relational algebra operations including 
 * selection, projection, union, difference, and natural join.
 *
 * The database maintains a data dictionary (catalog and columns relations)
 * to store metadata about all relations. Storage management uses a 
 * simulated disk with 256 blocks (256 bytes each) and a bitmap for 
 * block allocation. Base relations are stored using hash file 
 * organization with 16 data blocks and 4 overflow blocks, while 
 * derived relations use heap file organization with sequential storage.
 *
 * The system accepts commands from standard input in a two-character 
 * verb format:
 *   CR - Create base relation
 *   DE - Delete relation
 *   IN - Insert tuples
 *   RM - Remove tuples by primary key
 *   UP - Update existing tuples
 *   PR - Print relation
 *   SL - Selection operation
 *   PJ - Projection operation
 *   UN - Union operation
 *   DF - Difference operation
 *   NJ - Natural join operation
 *
 * COMPILE: gcc -Wall -o mydb mydb.c
 * RUN: ./mydb < mydb.in
 *
 * NOTES: 
 *   - Input commands must follow the specified format exactly
 *   - The program assumes syntactically correct input but performs 
 *     semantic validation (key uniqueness, relation existence, etc.)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* include mydb header file */
#include "mydb.h"

#define RECSIZE 63              //each tuple has 63 bytes (64 - 1 for flag)
#define BLKSIZE 256             //each disk block has 256 bytes
#define BLKFAC 4                //each block has 4 slots/tuples
#define DISKSIZE 256            //disk has 256 blocks
#define BLKMAX 16               //relation can have max 16 blocks
#define OVBLKMAX 4              //base relations can have max 4 overflow blocks

#define MAXATTR 16              //max 16 attributes for relation
#define MAXNAME 9               //8 chars + \0 for the name of relation
#define MAXRELATIONS 16         //max number of relations

FILE *mydb_input = NULL;        //readtoken reads from fmemopen buffer instead of stdin

typedef struct slot{            //slot inside disk block
    char flag;                  //0 - slot empty, 1 - slot full
    char tuple[RECSIZE];        //63 bytes
} slot_t;

slot_t datablk[BLKFAC];         //each datablock has 4 slots
char bitmapblk[DISKSIZE];       //determines if certain block is in use
char disk[DISKSIZE][BLKSIZE];                    

// typedef struct {                //catalog to hold metadata - one entry per relation
//     char relname[MAXNAME];
//     int kind;                   //0-base, 1-derived
//     int attsize;
//     int keysize;
//     int relsize;                //number of tuples stored
//     int relptr;                 //pointer to the header
// } catalog_t;

// typedef struct {                //column to metadata - hold one entry per attribute 
//     char relname[MAXNAME];
//     char attname[MAXNAME];
//     int attdomain;              //0-string, 1-int
//     int attposition;
// } column_t;

catalog_t catalog[MAXRELATIONS];//catalog has 16 relations
column_t columns[MAXRELATIONS * MAXATTR]; //there are 16*16 columns for each attribute in each relation

int catalogsize = 0;
int columnsize = 0;

int currslot[MAXRELATIONS];     //for sequentials scans to start from the position the last scan ended

// static int readtoken(char *output, int size){
//     int ch;
//     int i = 0;
//     if(size == 0)
//         return 0;

//     while(1){                      
//         ch = getchar();             //read one char
//         if (ch == EOF){             //if end of input
//             output[0] = '\0';       //add \0 to the end of word
//             return 0;               //no token
//         }
//         if(!isspace((unsigned char)ch))     //if char not space
//             break;                          //break
//     }

//     while(ch != EOF && !isspace((unsigned char)ch)){ //while not end of input or space
//         if(i + 1 < size)                    //if not the last char 
//             output[i++] = (char)ch;         //add char to array
//         ch = getchar();                     //get another char
//     }

//     output[i] = '\0';                       //add \0 to the end of token
//     return 1;
// }

static int readtoken(char *output, int size){
    FILE *src = mydb_input ? mydb_input : stdin;
    int ch;
    int i = 0;
    if(size == 0) return 0;
    while(1){
        ch = fgetc(src);
        if(ch == EOF){ output[0] = '\0'; return 0; }
        if(!isspace((unsigned char)ch)) break;
    }
    while(ch != EOF && !isspace((unsigned char)ch)){
        if(i + 1 < size) output[i++] = (char)ch;
        ch = fgetc(src);
    }
    output[i] = '\0';
    return 1;
}

static int readint(int *val){
    char token[20];
    if(!readtoken(token, sizeof(token)))    //if no token read
        return 0;                           //return 0
    *val = atoi(token);                     //else convert from char to int and store int in val
    return 1;
}

static int readchar(char *val){               
    char token[20];
    if (!readtoken(token, sizeof(token)))   //if no token read
        return 0;                           //return 0
    *val = token[0];                        //else store char in val
    return 1;
}

void diskread(int blocknum, char *buffer) {
    for (int i = 0; i < BLKSIZE; i++)       //loop through the whole block
        buffer[i] = disk[blocknum][i];      //copy each byte into buffer
}

void diskwrite(int blocknum, char *buffer) {
    for (int i = 0; i < BLKSIZE; i++)       //loop through the whole block
        disk[blocknum][i] = buffer[i];      //write each byte from buffer to disk
}

int allocateblock() {                       //find the next free block in bitmap and mark it occupied
    for (int i = 3; i < DISKSIZE; i++)      //loop through every block
        if (!bitmapblk[i]) {                //if the block is empty - 0
            bitmapblk[i] = 1;               //mark it used - 1
            return i;                       //return index
        }
    return -1;                              //disk fully occupied
}

int hashkey(char *tuple) {
    int sum = 0;
    for(int i = 0; tuple[i] != ' ' && tuple[i] != 0; i ++)  //loop until space or end of tuple 
        sum += tuple[i];                    //sum up all the characters and mod by 16 to find hashed key
    return sum % BLKMAX;
}

void disksetup() {                          //set up the disk
    bitmapblk[0] = bitmapblk[1] = bitmapblk[2] = 1; //allocate bits 0, 1, 2 for bitmap, catalog and column header
}

catalog_t* findname(char *name){            //find the relation in the catalog by name
    for(int i = 0; i < catalogsize; i ++) { //loop through the whole catalog
        if (strcmp(catalog[i].relname, name) == 0)  //if the parameter name matches name from catalog
            return &catalog[i];             //return that entry 
    }
    return NULL;                            //otherwise return null
}

int catalogindex(char *name) {              //finds the relation by name and returns its index
    for (int i = 0; i < catalogsize; i++){  //loop through the whole catalog
        if (strcmp(catalog[i].relname, name) == 0)  //if the parameter name matches name from catalog
            return i;                       //return its index
    }
    return -1;
}

void dbopen(char *relname, char *headerbuffer) {    //load header block into buffer
    catalog_t *relation = findname(relname);        //finds the relation by name
    diskread(relation->relptr, headerbuffer);       //read header block of relation from disk into buffer
}

void dbcreate(char *relname, char *headerbuffer) {
    int header = allocateblock();                   //find free block and mark it used - store block num in header
    diskwrite(header, headerbuffer);                //write relation's header from buffer to the block on disk

    for (int i = 0; i < BLKMAX + OVBLKMAX; i++)     //allocate blocks on disk for tuples + for overflow of the relation
        allocateblock();

    catalog_t *relation = findname(relname);        //find the relation by name
    relation->relptr = header;                      //make relation's ptr point to the header
}

void dbreset(char *relname) {
    int index = catalogindex(relname);              //get index of relation
    if (index >= 0)
        currslot[index] = 0;                        //reset position of the pointer to start of relation
}

// int dbread(char *relname, char *tuple) {            //read the next tuple into buffer 
//     int index = catalogindex(relname);              //get the index of the current relation by relname
//     catalog_t *relation = &catalog[index];          //get the pointer to the catalog entry for the relation at the specified index

//     int total;
//     if(relation->kind == 0)                         //if kind is 0 it's a base relation - it has max blocks + overflow
//         total = BLKMAX + OVBLKMAX;          
//     else                                            //if kind is 1 it's a deriived relation - it has just max blocks
//         total = BLKMAX;                         
    
//     int totalslots = total * BLKFAC;                //the total number of slots that need to be scanned - total blocks * 4 slots/block

//     while(currslot[index] < totalslots) {           //for every slot in every block
//         int blocknum = currslot[index] / BLKFAC;    //to get block number divide the currslot by the number of slots in the block
//         int slotnum = currslot[index] % BLKFAC;     //to get slot number mod the currslot by the number of slots in the block
//         currslot[index]++;                          //move to the next slot

//         char buffer[BLKSIZE];                       //allocate buffer
//         diskread(relation->relptr + 1 + blocknum, buffer); //read the block into buffer - data starts at relprt+1 + the specific block num
//         slot_t *slots = (slot_t *)buffer;           //cast to slot_t in order to use .flag

//         if (slots[slotnum].flag == 1) {             //if the slot at the specifc slot num has flag 1 = occupied
//             strncpy(tuple, slots[slotnum].tuple, RECSIZE - 1);  //copy the tuple into buffer - RECSIZE-1 for \0
//             return 1;                               //return 1 if tuple is found
//         }
//     }
//     return 0;                                       //return 0 when not found    
// }

int dbread(char *relname, char *tuple){
    int index = catalogindex(relname);
    if(index < 0) return 0;
    catalog_t *relation = &catalog[index];
    int total = (relation->kind == 0) ? BLKMAX + OVBLKMAX : BLKMAX;
    int totalslots = total * BLKFAC;

    while(currslot[index] < totalslots){
        int blocknum = currslot[index] / BLKFAC;
        int slotnum  = currslot[index] % BLKFAC;
        currslot[index]++;
        char buffer[BLKSIZE];
        diskread(relation->relptr + 1 + blocknum, buffer);
        slot_t *slots = (slot_t *)buffer;
        if(slots[slotnum].flag == 1){
            strncpy(tuple, slots[slotnum].tuple, RECSIZE - 1);
            return 1;
        }
    }
    return 0;
}

// int dbwrite(char *relname, char *tuple) {           //writes the tuple into relation
//     catalog_t *relation = findname(relname);        //find the relation by name
//     char buffer[BLKSIZE];                           //allocate buffer

//     for (int i = 0; i< BLKMAX; i++) {               //look for empty slot in all blocks
//         int blocknum = relation->relptr + 1 + i;    //get the block number - data starts at relptr + 1 + the index of the block
//         diskread(blocknum, buffer);                 //read the block from disk into buffer
//         slot_t *slots = (slot_t *)buffer;           //cast to slot_t in order to use .flag

//         for (int j = 0; j < BLKFAC; j++) {          //go through all the slots in the block
//             if (slots[j].flag == 0) {               //if the slot has flag 0 = empty
//                 slots[j].flag = 1;                  //mark occupied
//                 strncpy(slots[j].tuple, tuple, RECSIZE-1); //copy the tuple into the slot 
//                 diskwrite(blocknum, buffer);        //save the change back to disk
//                 relation->relsize++;                //increase the size of the relation
//                 return 1;                           //return 1 if tuple was inserted
//             }
//         }
//     }
//     return 0;                                       //else tuple not inserted
// }

int dbwrite(char *relname, char *tuple){
    catalog_t *relation = findname(relname);
    if(!relation) return 0;
    char buffer[BLKSIZE];
    for(int i = 0; i < BLKMAX; i++){
        int blocknum = relation->relptr + 1 + i;
        diskread(blocknum, buffer);
        slot_t *slots = (slot_t *)buffer;
        for(int j = 0; j < BLKFAC; j++){
            if(slots[j].flag == 0){
                slots[j].flag = 1;
                strncpy(slots[j].tuple, tuple, RECSIZE-1);
                diskwrite(blocknum, buffer);
                relation->relsize++;
                return 1;
            }
        }
    }
    return 0;
}


// int keyhit(char *existingtuple, char *key) {
//     int size = 0;                                        
//     while(key[size] != ' ' && key[size] != 0){          //get size of the key
//         size++;     
//     }
//     return strncmp(existingtuple, key, size) == 0;      //compare the key with the exisiting tuple
// }

int keyhit(char *existingtuple, char *key, int keysize){
    int size = 0;
    int spaces = 0;
    while(key[size] != 0){
        if(key[size] == ' '){
            spaces++;
            if(spaces == keysize) break;
        }
        size++;
    }
    return strncmp(existingtuple, key, size) == 0;
}

// int dbget(char *relname, char *tuple) {             //function to retrieve tuple with a key
//     catalog_t *relation = findname(relname);        //find the relation by name
//     int hash = hashkey(tuple);                      //get the key with hash function
//     int blocknum = relation->relptr + 1 + hash;     //get the block number - starts at relptr + 1 + the hashed key
//     char buffer[BLKSIZE];                           //allocate buffer
//     diskread(blocknum, buffer);                     //read the block from disk into buffer
//     slot_t *slots = (slot_t *)buffer;               
 
//     for (int i = 0; i < BLKFAC; i++) {              //go through all the slots in the block
//         if (slots[i].flag && keyhit(slots[i].tuple, tuple)) {   //if the slot is occupied and the keys match
//             strncpy(tuple, slots[i].tuple, RECSIZE-1);          //copy the tuple into the slot
//             return i + 1;                                       //return the slot 
//         }
//     }

//     for (int j = 0; j < OVBLKMAX; j++) {                        //if tuple not found in the block check overflow blocks
//         blocknum = relation->relptr + 1 + BLKMAX + j;           //overflow blocks start after blkmax blocks
//         diskread(blocknum, buffer);                             //read the overflow block into buffer
//         slots = (slot_t *)buffer;

//         for (int i = 0; i < BLKFAC; i++) {                      //for every slot in the block
//             if (slots[i].flag && keyhit(slots[i].tuple, tuple)) { //if the slot is occupied and the keys match
//                 strncpy(tuple, slots[i].tuple, RECSIZE-1);      //copy the tuple into the slot
//                 return i + 1;                                   //return the slot
//             }
//         }
//     }
//     return 0;
// }

int dbget(char *relname, char *tuple){
    catalog_t *relation = findname(relname);
    if(!relation) return 0;
    int keysize = relation->keysize;
    int hash = hashkey(tuple);
    int blocknum = relation->relptr + 1 + hash;
    char buffer[BLKSIZE];
    diskread(blocknum, buffer);
    slot_t *slots = (slot_t *)buffer;

    for(int i = 0; i < BLKFAC; i++)
        if(slots[i].flag && keyhit(slots[i].tuple, tuple, keysize)){
            strncpy(tuple, slots[i].tuple, RECSIZE-1);
            return i + 1;
        }

    for(int j = 0; j < OVBLKMAX; j++){
        blocknum = relation->relptr + 1 + BLKMAX + j;
        diskread(blocknum, buffer);
        slots = (slot_t *)buffer;
        for(int i = 0; i < BLKFAC; i++)
            if(slots[i].flag && keyhit(slots[i].tuple, tuple, keysize)){
                strncpy(tuple, slots[i].tuple, RECSIZE-1);
                return i + 1;
            }
    }
    return 0;
}

// void dbput(char *relname, char *tuple) {            //inserts the given tuple into a free slot in the data buffer and flushes the buffer
//     catalog_t *relation = findname(relname);        //find the relation by name
//     int hash = hashkey(tuple);                      //get the key with hash function
//     int blocknum = relation->relptr + 1 + hash;     //get the block number - starts at relptr + 1 + the hashed key
//     char buffer[BLKSIZE];                           //allocate buffer
//     diskread(blocknum, buffer);                     //read the block from disk into buffer
//     slot_t *slots = (slot_t *)buffer;               

//     for (int i = 0; i < BLKFAC; i++) {              //go through all the slots in the block
//         if (slots[i].flag == 0) {                   //if the slot has flag 0 - empty
//             slots[i].flag = 1;                      //mark the slot as used
//             strncpy(slots[i].tuple, tuple, RECSIZE-1); //copy the tuple into the slot
//             diskwrite(blocknum, buffer);            //save the modified block to the disk
//             relation->relsize++;                    //increase the size of relation
//             return;
//         }
//     }
  
//     for (int j = 0; j < OVBLKMAX; j++) {            //if tuple not found in the block check overflow blocks
//         blocknum = relation->relptr + 1 + BLKMAX + j; //overflow blocks start after blkmax blocks
//         diskread(blocknum, buffer);                 //read the overflow block into buffer
//         slots = (slot_t *)buffer;

//         for (int i = 0; i < BLKFAC; i++) {          //go through all the slots in the block
//             if (slots[i].flag == 0) {               //if the slot has flag 0 - empty
//                 slots[i].flag = 1;                  //mark the slot as used
//                 strncpy(slots[i].tuple, tuple, RECSIZE-1);  //copy the tuple into the slot
//                 diskwrite(blocknum, buffer);        //save the modified block to the disk
//                 relation->relsize++;                //increase the size of relation
//                 return;
//             }
//         }
//     }
// }
 
// void dbupdate(char *relname, int slotnum, char *tuple) {    //updates the tuple stored in the specified slot and flushes the data buffer
//     catalog_t *relation = findname(relname);                //find relation by name
//     int blocknum = relation->relptr + 1 + hashkey(tuple);   //data starts at relprt+1 + the key
//     char buffer[BLKSIZE];                                   //allocate buffer

//     diskread(blocknum, buffer);                             //read block from disk into buffer
//     slot_t *slots = (slot_t *)buffer;                       //cast to slot_t to get .tuple
//     strncpy(slots[slotnum - 1].tuple, tuple, RECSIZE-1);    //write the tuple into the slot - slot -1 due to dbget
//     diskwrite(blocknum, buffer);                            //write the modified disk back to disk
// }
 
// void dbremove(char *relname, int slotnum, char *tuple) {    //deletes the tuple stored in the specified slot and flushes the data buffer
//     catalog_t *relation = findname(relname);                //finds the relation by name
//     int blocknum = relation->relptr + 1 + hashkey(tuple);   //data starts at relprt+1 + the key
//     char buffer[BLKSIZE];                                   //allocate buffer
//     diskread(blocknum, buffer);                             //read block from disk into buffer
//     slot_t *slots = (slot_t *)buffer;                       //cast to slot_t to get .tuple
//     slots[slotnum-1].flag = 0;                              //set the flag to 0 - empty
//     diskwrite(blocknum, buffer);                            //write the modified disk back to disk
//     relation->relsize--;                                    //decrease the size of relation
// }   

void dbput(char *relname, char *tuple){
    catalog_t *relation = findname(relname);
    if(!relation) return;
    int hash = hashkey(tuple);
    int blocknum = relation->relptr + 1 + hash;
    char buffer[BLKSIZE];
    diskread(blocknum, buffer);
    slot_t *slots = (slot_t *)buffer;

    for(int i = 0; i < BLKFAC; i++){
        if(slots[i].flag == 0){
            slots[i].flag = 1;
            strncpy(slots[i].tuple, tuple, RECSIZE-1);
            diskwrite(blocknum, buffer);
            relation->relsize++;
            return;
        }
    }
    for(int j = 0; j < OVBLKMAX; j++){
        blocknum = relation->relptr + 1 + BLKMAX + j;
        diskread(blocknum, buffer);
        slots = (slot_t *)buffer;
        for(int i = 0; i < BLKFAC; i++){
            if(slots[i].flag == 0){
                slots[i].flag = 1;
                strncpy(slots[i].tuple, tuple, RECSIZE-1);
                diskwrite(blocknum, buffer);
                relation->relsize++;
                return;
            }
        }
    }
}

void dbupdate(char *relname, int slotnum, char *tuple){
    catalog_t *relation = findname(relname);
    if(!relation) return;
    int blocknum = relation->relptr + 1 + hashkey(tuple);
    char buffer[BLKSIZE];
    diskread(blocknum, buffer);
    slot_t *slots = (slot_t *)buffer;
    strncpy(slots[slotnum - 1].tuple, tuple, RECSIZE-1);
    diskwrite(blocknum, buffer);
}

void dbremove(char *relname, int slotnum, char *tuple){
    catalog_t *relation = findname(relname);
    if(!relation) return;
    int blocknum = relation->relptr + 1 + hashkey(tuple);
    char buffer[BLKSIZE];
    diskread(blocknum, buffer);
    slot_t *slots = (slot_t *)buffer;
    slots[slotnum-1].flag = 0;
    diskwrite(blocknum, buffer);
    relation->relsize--;
}


void dbclose(char *relname) {                               //function flushes the data buffer if it contains any tuple
    catalog_t *relation = findname(relname);                //find the relation by name
    char buffer[BLKSIZE];                                   //allocate buffer
    memset(buffer, 0, BLKSIZE);                             //clear all the slots in buffer

    for (int i = 0; i < (int)sizeof(catalog_t); i++)        //copy the catalog into buffer so we don's lose the whole db ???
        buffer[i] = ((char *)relation)[i];          
    diskwrite(relation->relptr, buffer);                    //write the buffer to disk  
}

// void dbdelete(char *relname) {                              //function used to delete a relation
//     for (int i = 0; i < catalogsize; i++) {                 //go through the whole catalog
//         if (strcmp(catalog[i].relname, relname) == 0) {     //if the name matches relation
//             int headerblock = catalog[i].relptr;            //save header block
//             int total;
//             if(catalog[i].kind == 0)                        //if base relation
//                 total = BLKMAX + OVBLKMAX;                  //total blocks are usual block + overflow
//             else
//                 total = BLKMAX;                             //if derived just usual blocks

//             for (int i = 0; i <= total; i++){               //mark blocks as empty
//                 bitmapblk[headerblock + i] = 0; 
//             }

//             int index = 0;
//             for (int j = 0; j < columnsize; j++){           //for all the columns 
//                 if (strcmp(columns[j].relname, relname) != 0)  //if the name doesn't match relation
//                     columns[index++] = columns[j];          //keep the column
//             }
//             columnsize = index;                             //update column size to new size

//             for (int j = i; j < catalogsize - 1; j++)
//                 catalog[j] = catalog[j+1];                  //shift each entry one position left
            
//             catalogsize--;                                  //reduce the catalog size
            
//             return;
//         }
//     }
// }

void dbdelete(char *relname){
    for(int i = 0; i < catalogsize; i++){
        if(strcmp(catalog[i].relname, relname) == 0){
            int headerblock = catalog[i].relptr;
            int total = (catalog[i].kind == 0) ? BLKMAX + OVBLKMAX : BLKMAX;

            for(int b = 0; b <= total; b++){        //use 'b' not 'i' - avoids shadowing outer loop
                bitmapblk[headerblock + b] = 0;
                char zeros[BLKSIZE];
                memset(zeros, 0, BLKSIZE);
                diskwrite(headerblock + b, zeros);  //zero out block so stale data doesn't reappear
            }

            int index = 0;
            for(int j = 0; j < columnsize; j++)
                if(strcmp(columns[j].relname, relname) != 0)
                    columns[index++] = columns[j];
            columnsize = index;

            for(int j = i; j < catalogsize - 1; j++)  //i is correct - outer loop catalog index
                catalog[j] = catalog[j+1];
            catalogsize--;
            return;
        }
    }
}


void create(){                                      //for CR command
    char r[MAXNAME];                                //relation
    int n;                                          //number of attributes
    int k;                                          //primary key

    readtoken(r, sizeof(r));                        //read from input
    readint(&n);
    readint(&k);

    catalog_t ctlog;                                //create catalog entry
    strcpy(ctlog.relname, r);                       //assign the values to catalog entry
    ctlog.kind = 0; 
    ctlog.attsize = n; 
    ctlog.keysize = k; 
    ctlog.relsize = 0; 
    ctlog.relptr = -1;                              //no header block assigned yet

    catalog[catalogsize++] = ctlog;                 //add the entry to catalog and increase the size

    char buffer[BLKSIZE];                           //allocate buffer
    dbcreate(r, buffer);                            //allocate disk blocks

    for(int i = 0; i < n; i++){                     //go through each attribute
        char name[MAXNAME];
        char domain;
    
        readtoken(name, sizeof(name));              //read the name and domain for relation from input
        readchar(&domain);

        column_t clmn;                              //create column entry

        strcpy(clmn.relname, r);                    //copy relation and attribute name to column entry
        strcpy(clmn.attname, name);
        if(domain == 'I')                           //if "I" integer else string
            clmn.attdomain = 1;                     //mark domain 1 for integer
        else 
            clmn.attdomain = 0;                     //mark domain 0 for string

        clmn.attposition = i;                       //mark position sequentially  
        columns[columnsize++] = clmn;               //add the entry to column and increase the size
    }
}

// void delete_func() {                                //delete the relation named r
//     char r[MAXNAME];
//     readtoken(r, sizeof(r));                        //read the relation name from input
//     dbclose(r);                                     //flush data to disk before deleting
//     dbdelete(r);                                    //delete the relation
// }

void delete_func(){
    char r[MAXNAME];
    readtoken(r, sizeof(r));
    dbdelete(r);                //dbclose removed - not needed without durability
}

// int splitattrs(char *tuple, char buffer[][MAXNAME]) {  //for splitting tuple into attributes
//     char temp[RECSIZE];                             //allocate buffer
//     strncpy(temp, tuple, RECSIZE-1);                //copy tuple into buffer
//     int n = 0;
//     char *token = strtok(temp, " ");                //tokenize the tuple with space
//     while (token && n < MAXATTR) {
//         strncpy(buffer[n++], token, MAXNAME-1);     //copy the each token - attribute into buffer array 
//         token = strtok(NULL, " ");                  //continue from where it ended
//     }
//     return n;                                       //return number of attributes
// }

int splitattrs(char *tuple, char buffer[][MAXNAME]){
    char temp[RECSIZE];
    strncpy(temp, tuple, RECSIZE-1);
    int n = 0;
    char *saveptr;                              //thread-safe strtok_r state
    char *token = strtok_r(temp, " ", &saveptr);
    while(token && n < MAXATTR){
        strncpy(buffer[n++], token, MAXNAME-1);
        token = strtok_r(NULL, " ", &saveptr);
    }
    return n;
}

void joinattrs(char buffer[][MAXNAME], int numofattr, char *tuple) { //function to join attributes into tuples
    tuple[0] = 0;                                   //clear tuple string before joining
    for (int i = 0; i < numofattr; i++) {           //for all the attributes in the buffer
        if (i > 0)                                  //except the first one
            strcat(tuple, " ");                     //add space before each word 
        strncat(tuple, buffer[i], MAXNAME-1);       //add current attribute to the tuple
    }
}

int findattr(char *relname, char *attname) {        //find index of attribute in a relation
    for (int i = 0; i < columnsize; i++)            //loop through the whole column
        if (strcmp(columns[i].relname, relname) == 0 && strcmp(columns[i].attname, attname) == 0) //if the relation and attribute name match the one in column
            return columns[i].attposition;          //return position of attribute
    return -1;                                      //not found
}

void readtuple(char *relname, char *tuple) {        //read one tuple from input into string
    catalog_t *relation = findname(relname);        //finds the relation by name
    char buffer[MAXATTR][MAXNAME];                  //allocate buffer
    for (int i = 0; i < relation->attsize; i++)     //for all the attributes in the relation 
        readtoken(buffer[i], sizeof(buffer[i]));    //read each attribute into buffer
    tuple[0] = 0;                                   //clear tuple string
    joinattrs(buffer, relation->attsize, tuple);    //call joinattrs to join attributes into one tuple
}

void insert() {                                     //insert given n tuples in the base relation named r
    char r[MAXNAME];
    int n;                                          
    readtoken(r, sizeof(r));                        //read relation name and number of tuples to insert from input
    readint(&n);

    for (int i = 0; i < n; i++) {                   //for each tuple
        char tuple[RECSIZE];                        //create tuple 
        readtuple(r, tuple);                        //read attributes from input and join them into a tuple string

        char copy[RECSIZE];
        strncpy(copy, tuple, RECSIZE-1);            //copy tuple for dbget since it overwrites
        if (dbget(r, copy)) {                       //check tuple with same key already exists
            printf("Duplicated key\n");
            continue;                               //skip if duplicate
        }
        dbput(r, tuple);                            //insert tuple into relation
    }
}

void remove_func() {                                //remove from the base relation r, n tuples specified by their primary key
    char r[MAXNAME];                        
    int n;
    readtoken(r, sizeof(r));                        //read relation name and number of tuples to insert from input
    readint(&n);

    for (int i = 0; i < n; i++) {                   //for each tuple
        char key[MAXNAME];                  
        readtoken(key, sizeof(key));                //read the key for the tuple

        char buffer[RECSIZE];                       //create buffer
        strncpy(buffer, key, MAXNAME-1);            //copy key into the buffer so it's the same size 

        int slot = dbget(r, buffer);                //find the slot in the relation based on the tuple key
        if (!slot) {                                //check if key exists
            printf("Key not found\n");
            continue;                               //skip if not found
        }
        dbremove(r, slot, buffer);                  //delete the tuple at the slot
    }
}

// void update() {                                     //update the base relation r by replacing n existing tuples by the given n tuples
//     char r[MAXNAME];
//     int n;  
//     readtoken(r, sizeof(r));                        //read relation name and number of tuples to insert from input
//     readint(&n);

//     for (int i = 0; i < n; i++) {                   //for each tuple
//         char tuple[RECSIZE];                        //create buffer
//         readtuple(r, tuple);                        //read and join attributes into a tuple

//         char exstuple[RECSIZE];                     //for dbget to store the existing tuple
//         strncpy(exstuple, tuple, RECSIZE-1);        //copy the tuple into the exstuple so it's the same size

//         int slot = dbget(r, exstuple);              //find the slot in the relation based on the existing tuple's key
//         if (!slot) {                                //check if key exists
//             printf("Key not found\n");
//             continue;                               //skip if not found
//         }
//         dbupdate(r, slot, tuple);                   //update the slot with new tuple
//     }
// }

void update(){
    char r[MAXNAME];
    int n;
    readtoken(r, sizeof(r));
    readint(&n);

    catalog_t *relation = findname(r);
    if(!relation) return;

    for(int i = 0; i < n; i++){
        int tokencount;
        readint(&tokencount);                   //read token count sent by client

        char allbuffer[MAXATTR * 2][MAXNAME];
        for(int j = 0; j < tokencount; j++)
            readtoken(allbuffer[j], MAXNAME);

        int nonkeycount = relation->attsize - relation->keysize;
        char newattrs[MAXATTR][MAXNAME];

        if(tokencount == relation->attsize){
            //full new tuple format
            for(int j = 0; j < relation->attsize; j++)
                strncpy(newattrs[j], allbuffer[j], MAXNAME-1);
        } else {
            //old tuple + new non-key values format
            //key from first keysize tokens
            for(int j = 0; j < relation->keysize; j++)
                strncpy(newattrs[j], allbuffer[j], MAXNAME-1);
            //new non-key values from last nonkeycount tokens
            for(int j = 0; j < nonkeycount; j++)
                strncpy(newattrs[relation->keysize + j], allbuffer[relation->attsize + j], MAXNAME-1);
        }

        //build old tuple for key lookup
        char oldattrs[MAXATTR][MAXNAME];
        for(int j = 0; j < relation->attsize; j++)
            strncpy(oldattrs[j], allbuffer[j], MAXNAME-1);
        char oldtuple[RECSIZE];
        oldtuple[0] = 0;
        joinattrs(oldattrs, relation->attsize, oldtuple);

        char exstuple[RECSIZE];
        strncpy(exstuple, oldtuple, RECSIZE-1);
        int slot = dbget(r, exstuple);
        if(!slot){ printf("Key not found\n"); continue; }

        char newtuple[RECSIZE];
        newtuple[0] = 0;
        joinattrs(newattrs, relation->attsize, newtuple);
        dbupdate(r, slot, newtuple);
    }
}

// void print() {                                      //print the relation r on the standard output device in the following format
//     char r[MAXNAME];
//     readtoken(r, sizeof(r));                        //read the relation name from input
//     //scanf("%8s", r);                                //scan the relation name from input

//     catalog_t *relation = findname(r);              //find the name of the relation in the catalog
//     int numofattrs = relation->attsize;             //get the number of attributes in the column            

//     printf("%s\n", r);                              //print the relation name
//     for (int i = 0; i < numofattrs; i++) {          //for each attribute    
//         for (int j = 0; j < columnsize; j++) {      //go through the column
//             if (strcmp(columns[j].relname, r) == 0 && columns[j].attposition == i) { //if relation name and attribute index match  
//                 if (i > 0)                          
//                     printf(" ");                    //print space for all but the first attribute
//                 printf("%s", columns[j].attname);   //print the attribute name at the index in the column
//                 break;
//             }
//         }
//     }
//     printf("\n");

//     dbreset(r);                                     //reset the scan position to 0
//     char tuple[RECSIZE];        
//     while (dbread(r, tuple)) {                      //read all the tuples in the relation
//         char buffer[MAXATTR][MAXNAME];
//         int splittuple = splitattrs(tuple, buffer); //split the attributes in the tuple into buffer

//         for (int k = 0; k < splittuple; k++) {      //for each of the attributes
//             if (k > 0) 
//                 printf(" ");                        //print space before each attribute except first
//             printf("%s", buffer[k]);                //print each attribute from buffer
//         }
//         printf("\n");
//     }
//}

void print(){
    char r[MAXNAME];
    readtoken(r, sizeof(r));
    catalog_t *relation = findname(r);
    if(!relation) return;                           //null guard - relation may have been deleted
    int numofattrs = relation->attsize;

    printf("%s\n", r);
    for(int i = 0; i < numofattrs; i++){
        for(int j = 0; j < columnsize; j++){
            if(strcmp(columns[j].relname, r) == 0 && columns[j].attposition == i){
                if(i > 0) printf(" ");
                printf("%s", columns[j].attname);
                break;
            }
        }
    }
    printf("\n");

    dbreset(r);
    char tuple[RECSIZE];
    while(dbread(r, tuple)){
        char buffer[MAXATTR][MAXNAME];
        int splittuple = splitattrs(tuple, buffer);
        for(int k = 0; k < splittuple; k++){
            if(k > 0) printf(" ");
            printf("%s", buffer[k]);
        }
        printf("\n");
    }
}

// void derivedrel(char *name, int numofattrs, int kind) { //create derived relation
//     catalog_t ctlog;                                    //create catalog entry
    
//     strcpy(ctlog.relname, name);                        //set relation name
//     ctlog.kind = kind;                                  //set kind
//     ctlog.attsize = numofattrs;                         //set num of attributes
//     ctlog.keysize = numofattrs;                         //for derived all attrs form the key
//     ctlog.relsize = 0;                                  //no tuples yet
//     ctlog.relptr = -1;                                  //no block yet
//     catalog[catalogsize++] = ctlog;                     //add to catalog
    
//     char buffer[BLKSIZE];                               //allocate buffer
//     dbcreate(name, buffer);                             //create the relation on disk
// }

void derivedrel(char *name, int numofattrs, int kind){
    catalog_t ctlog;
    strcpy(ctlog.relname, name);
    ctlog.kind = kind;
    ctlog.attsize = numofattrs;
    ctlog.keysize = numofattrs;
    ctlog.relsize = 0;
    ctlog.relptr = -1;
    catalog[catalogsize++] = ctlog;

    char buffer[BLKSIZE];
    dbcreate(name, buffer);

    //zero out all allocated blocks so stale data doesn't reappear
    catalog_t *relation = findname(name);
    char zeros[BLKSIZE];
    memset(zeros, 0, BLKSIZE);
    for(int i = 0; i <= BLKMAX; i++)
        diskwrite(relation->relptr + i, zeros);
}


// void copycolumns(char *source, char *destination) {     //for copying attributes from one relation to another
//     catalog_t *relation = findname(source);             //find source relation
//     int numofattrs = relation->attsize;                 //get number of attributes

//     for (int i = 0; i < numofattrs; i++) {              //for each attribute
//         for (int j = 0; j < columnsize; j++) {          //for each column
//             if (strcmp(columns[j].relname, source) == 0 && columns[j].attposition == i) { //if relation name and attribute index match
//                 column_t clmn = columns[j];             //copy the column entry
//                 strcpy(clmn.relname, destination);      //update relation name to destination name
//                 columns[columnsize++] = clmn;           //add the copied entry to columns array and increase size
//                 break;
//             }
//         }
//     }
// }

void copycolumns(char *source, char *destination){
    catalog_t *relation = findname(source);
    if(!relation) return;                           //null guard - source may have been deleted
    int numofattrs = relation->attsize;
    for(int i = 0; i < numofattrs; i++){
        for(int j = 0; j < columnsize; j++){
            if(strcmp(columns[j].relname, source) == 0 && columns[j].attposition == i){
                column_t clmn = columns[j];
                strcpy(clmn.relname, destination);
                columns[columnsize++] = clmn;
                break;
            }
        }
    }
}

// void union_func() {                                     //create a new derived relation r which is the union of the relation p and q
//     char p[MAXNAME];                                    //first relation 
//     char q[MAXNAME];                                    //second relation 
//     char result[MAXNAME];                               //resulting relation
//     readtoken(p, sizeof(p));                            //read the two relations and result name from input
//     readtoken(q, sizeof(q));
//     readtoken(result, sizeof(result));
    
//     catalog_t *relation1 = findname(p);                 //find first relation in catalog
//     derivedrel(result, relation1->attsize, 1);          //create result relation with same number of attrs as first relation
//     copycolumns(p, result);                             //copy first relation's columns directly to result

//     dbreset(p);                                         //reset scan to the start of first relation
//     char tuple[RECSIZE];
//     while (dbread(p, tuple))                            //read each tuple from first relation
//         dbwrite(result, tuple);                         //write to result relation

//     dbreset(q);                                         //reset scan to start of second relation
//     while (dbread(q, tuple)) {                          //read each tuple from second relation
//         char qbuffer[MAXATTR][MAXNAME];
//         splitattrs(tuple, qbuffer);                     //split 2nd relation tuple into attributes

//         char pbuffer[MAXATTR][MAXNAME];
//         for (int i = 0; i < relation1->attsize; i++) {  //for each attribute in first relation
//             for (int j = 0; j < columnsize; j++) {      //search through all columns to find attr at position i in 1st relation
//                 if (strcmp(columns[j].relname, p) == 0 && columns[j].attposition == i) { //if name and attribute position match
//                     int qposition = findattr(q, columns[j].attname);  //find the same attribute name in 2nd relation and get the index
//                     if (qposition >= 0)              
//                         strncpy(pbuffer[i], qbuffer[qposition], MAXNAME-1); //copy 2nd relations attribute into 1st relation buffer
//                     break;
//                 }
//             }
//         }
//         char output[RECSIZE];                           
//         output[0] = 0;                                  //clear output buffer
//         joinattrs(pbuffer, relation1->attsize, output); //join attributes back into tuple string

//         int qindex = catalogindex(q);                   //get rel2 catalog index
//         int currqindex = currslot[qindex];              //save current rel2 index since dbread overwrites
        
//         int duplicate = 0; 
//         dbreset(result);                                //reset scan position for result to start
//         char checktuple[RECSIZE];                       
//         while (dbread(result, checktuple)) {            //as long as the tuple already in result
//             if (strcmp(checktuple, output) == 0){       //if the tuples match - duplicate
//                 duplicate = 1; 
//                 break;
//             }
//         }
//         currslot[qindex] = currqindex;                  //restore current rel2 index to before duplicate check

//         if (!duplicate)
//             dbwrite(result, output);                    //only add tuple if not already in result relation
//         }
// }

void union_func(){
    char p[MAXNAME], q[MAXNAME], result[MAXNAME];
    readtoken(p, sizeof(p));
    readtoken(q, sizeof(q));
    readtoken(result, sizeof(result));

    catalog_t *relation1 = findname(p);
    if(!relation1) return;                          //null guard

    derivedrel(result, relation1->attsize, 1);
    copycolumns(p, result);

    dbreset(p);
    char tuple[RECSIZE];
    while(dbread(p, tuple)) dbwrite(result, tuple);

    dbreset(q);
    while(dbread(q, tuple)){
        char qbuffer[MAXATTR][MAXNAME];
        splitattrs(tuple, qbuffer);
        char pbuffer[MAXATTR][MAXNAME];
        for(int i = 0; i < relation1->attsize; i++){
            for(int j = 0; j < columnsize; j++){
                if(strcmp(columns[j].relname, p) == 0 && columns[j].attposition == i){
                    int qposition = findattr(q, columns[j].attname);
                    if(qposition >= 0)
                        strncpy(pbuffer[i], qbuffer[qposition], MAXNAME-1);
                    break;
                }
            }
        }
        char output[RECSIZE];
        output[0] = 0;
        joinattrs(pbuffer, relation1->attsize, output);

        int qindex = catalogindex(q);
        int currqindex = currslot[qindex];

        int duplicate = 0;
        dbreset(result);
        char checktuple[RECSIZE];
        while(dbread(result, checktuple))
            if(strcmp(checktuple, output) == 0){ duplicate = 1; break; }
        currslot[qindex] = currqindex;

        if(!duplicate) dbwrite(result, output);
    }
}


// void difference() {                                     //create a new derived relation r which is the difference of p and q, that is, p - q
//     char p[MAXNAME];                                    //first relation 
//     char q[MAXNAME];                                    //second relation 
//     char result[MAXNAME];                               //resulting relation
//     readtoken(p, sizeof(p));                            //read the two relations and result name
//     readtoken(q, sizeof(q));
//     readtoken(result, sizeof(result));

//     catalog_t *relation1 = findname(p);                 //find 1st relation in catalog
//     catalog_t *relation2 = findname(q);                 //find 2nd relation in catalog
//     derivedrel(result, relation1->attsize, 1);          //create result relation with same number of attrs as first relation
//     copycolumns(p, result);                             //copy first relation's columns to result

//     dbreset(p);                                         //reset scan to start of first relation
//     char tuple[RECSIZE];
//     while (dbread(p, tuple)) {                          //for each tuple in 1st relation
//         char pbuffer[MAXATTR][MAXNAME];
//         splitattrs(tuple, pbuffer);                     //split tuple into attributes and copy into buffer

//         char qbuffer[MAXATTR][MAXNAME];
//         for (int i = 0; i < relation2->attsize; i++) {  //for each attribute index in 2nd relation
//             for (int j = 0; j < columnsize; j++) {      //find attr at position i
//                 if (strcmp(columns[j].relname, q) == 0 && columns[j].attposition == i) { //if name and attribute position match
//                     int pindex = findattr(p, columns[j].attname);  //find same attr in rel1
//                     if (pindex >= 0) 
//                         strncpy(qbuffer[i], pbuffer[pindex], MAXNAME-1); //copy 1st relation attribute into 2nd relations buffer
//                     break;
//                 }
//             }
//         }
//         char output[RECSIZE]; 
//         output[0] = 0;                                  //clear output buffer
//         joinattrs(qbuffer, relation2->attsize, output); //join reordered attributes from 1st relation into tuple string
//         if (!dbget(q, output))                          
//             dbwrite(result, tuple);                     //only add to result the attributes from p if not already in result from attributes in q
//     }
// }

void difference(){
    char p[MAXNAME], q[MAXNAME], result[MAXNAME];
    readtoken(p, sizeof(p));
    readtoken(q, sizeof(q));
    readtoken(result, sizeof(result));

    catalog_t *relation1 = findname(p);
    catalog_t *relation2 = findname(q);
    if(!relation1 || !relation2) return;            //null guard

    derivedrel(result, relation1->attsize, 1);
    copycolumns(p, result);

    dbreset(p);
    char tuple[RECSIZE];
    while(dbread(p, tuple)){
        char pbuffer[MAXATTR][MAXNAME];
        splitattrs(tuple, pbuffer);
        char qbuffer[MAXATTR][MAXNAME];
        for(int i = 0; i < relation2->attsize; i++){
            for(int j = 0; j < columnsize; j++){
                if(strcmp(columns[j].relname, q) == 0 && columns[j].attposition == i){
                    int pindex = findattr(p, columns[j].attname);
                    if(pindex >= 0)
                        strncpy(qbuffer[i], pbuffer[pindex], MAXNAME-1);
                    break;
                }
            }
        }
        char output[RECSIZE];
        output[0] = 0;
        joinattrs(qbuffer, relation2->attsize, output);
        if(!dbget(q, output)) dbwrite(result, tuple);
    }
}

// void projection() {                                     //create a new derived relation q which is the projection of the relation p on the given n attributes
//     char p[MAXNAME];
//     char result[MAXNAME]; 
//     int numofattr;
//     readtoken(p, sizeof(p));                            //read 1st relation, result name and number of attributes
//     readtoken(result, sizeof(result));
//     readint(&numofattr);

//     char attnames[MAXATTR][MAXNAME];

//     for (int i = 0; i < numofattr; i++) 
//         readtoken(attnames[i], sizeof(attnames[i]));    //read each attribute name to buffer

//     derivedrel(result, numofattr, 1);                   //create derived relation - result with numofattr attributes and kind 1 for derived

//     for (int i = 0; i < numofattr; i++) {               //for each attribute to project
//         for (int j = 0; j < columnsize; j++) {          //find it in rel1 columns
//             if (strcmp(columns[j].relname, p) == 0 && strcmp(columns[j].attname, attnames[i]) == 0) { //if the relation and attribute name match
//                 column_t clmn = columns[j];             //copy the column entry
//                 strcpy(clmn.relname, result);           //update the relation name to result
//                 clmn.attposition = i;                   //set new attr position in result to current attribute index
//                 columns[columnsize++] = clmn;           //add to columns array and increase size
//                 break;
//             }
//         }
//     }

//     dbreset(p);                                         //reset scan to start of rel1
//     char tuple[RECSIZE];
//     while (dbread(p, tuple)) {                          //for each tuple in rel1
//         char pbuffer[MAXATTR][MAXNAME];
//         splitattrs(tuple, pbuffer);                     //split tuple into attributes

//         char resultbuffer[MAXATTR][MAXNAME];
//         for (int i = 0; i < numofattr; i++) {           //for each projected attribute from p
//             int pindex = findattr(p, attnames[i]);      //find the position in p
//             if (pindex >= 0) 
//                 strncpy(resultbuffer[i], pbuffer[pindex], MAXNAME-1); //copy the attribute into result attributes
//         }
//         char output[RECSIZE]; 
//         output[0] = 0;                                  //clear output buffer
//         joinattrs(resultbuffer, numofattr, output);     //join projected fields into tuple string
//         char temp[RECSIZE]; strncpy(temp, output, RECSIZE-1); //copy for dbget since it overwrites the buffer
        
//         int duplicate = 0; 
//         dbreset(result);                                //reset scan position for result to start
//         char checktuple[RECSIZE];                       
//         while (dbread(result, checktuple)) {            //as long as the tuple already in result
//             if (strcmp(checktuple, output) == 0){       //if the tuples match - duplicate
//                 duplicate = 1; 
//                 break;
//             }
//         }
//         if (!duplicate)
//             dbwrite(result, output);                    //only add tuple if not already in result relation
//         }
// }

// void selection() {                                      //create a new derived relation q which consists of tuples from p that satisfy the conjunction of the given n conditions
//     char p[MAXNAME];
//     char result[MAXNAME]; 
//     int numofcond;
//     readtoken(p, sizeof(p));                            //read relation, result name and number of conditions
//     readtoken(result, sizeof(result));
//     readint(&numofcond);

//     char attnames[MAXATTR][MAXNAME];
//     char operators[MAXATTR][MAXNAME];
//     char vals[MAXATTR][MAXNAME];

//     for (int i = 0; i < numofcond; i++) {               //for each condition
//         readtoken(attnames[i], sizeof(attnames[i]));    //read attribute, operator and value
//         readtoken(operators[i], sizeof(operators[i]));
//         readtoken(vals[i], sizeof(vals[i]));
//     }
//     catalog_t *relation1 = findname(p);                 //find relation in catalog by name

//     derivedrel(result, relation1->attsize, 1);          //create derived relation - result with numofattr attributes
//     copycolumns(p, result);                             //copy rel1 columns to result

//     dbreset(p);                                         //reset scan to start of rel1
//     char tuple[RECSIZE];
//     while (dbread(p, tuple)) {                          //for each tuple in rel1
//         char attrs[MAXATTR][MAXNAME];
//         int numattr = splitattrs(tuple, attrs);         //split tuple into attributes

//         int found = 1;                 
//         for (int i = 0; i < numofcond && found; i++) {  //check each condition if not found stop
//             int index = findattr(p, attnames[i]);       //find index of attribute
            
//             if (index < 0 || index >= numattr){        
//                 found = 0;                              //attribute not found in relation
//                 break;                                  
//             }     

//             int domain = 0;
//             for (int j = 0; j < columnsize; j++)        //find the domain of the attribute
//                 if (strcmp(columns[j].relname, p) == 0 && strcmp(columns[j].attname, attnames[i]) == 0){ //if relation and attribute name match
//                     domain = columns[j].attdomain;      //assign attribute type - string or int
//                     break; 
//                 }

//             int val = 0;                                    
//             if(domain == 1) {                           //if attribute is int 
//                 int attribute = atoi(attrs[index]);     //convert to int
//                 int value = atoi(vals[i]);              //convert to int
                
//                 if(attribute > value)
//                     val = 1;
//                 else if(attribute < value)           
//                     val = -1;
//                 else 
//                     val = 0;
//             } 
//             else if(domain == 0)                        //if attribute is string
//                 val = strcmp(attrs[index], vals[i]);    //compare strings

//             if(strcmp(operators[i], "==") == 0 && val == 0)      
//                 found = 1;                 
//             else if(strcmp(operators[i], "!=") == 0 && val != 0)   
//                 found = 1;                 
//             else if(strcmp(operators[i], ">") == 0 && val > 0)    
//                 found = 1;                  
//             else if(strcmp(operators[i], ">=") == 0 && val >= 0)   
//                 found = 1;                 
//             else if(strcmp(operators[i], "<") == 0 && val < 0)  
//                 found = 1;                  
//             else if(strcmp(operators[i], "<=") == 0 && val <= 0)
//                 found = 1;                 
//             else 
//                 found = 0;
//         }
//         if(found) 
//             dbwrite(result, tuple);                     //if tuple found and matches conditions, add to result
//     }
// }

void projection(){
    char p[MAXNAME], result[MAXNAME];
    int numofattr;
    readtoken(p, sizeof(p));
    readtoken(result, sizeof(result));
    readint(&numofattr);

    char attnames[MAXATTR][MAXNAME];
    for(int i = 0; i < numofattr; i++)
        readtoken(attnames[i], sizeof(attnames[i]));

    catalog_t *relation = findname(p);
    if(!relation) return;                           //null guard

    derivedrel(result, numofattr, 1);

    for(int i = 0; i < numofattr; i++){
        for(int j = 0; j < columnsize; j++){
            if(strcmp(columns[j].relname, p) == 0 && strcmp(columns[j].attname, attnames[i]) == 0){
                column_t clmn = columns[j];
                strcpy(clmn.relname, result);
                clmn.attposition = i;
                columns[columnsize++] = clmn;
                break;
            }
        }
    }

    dbreset(p);
    char tuple[RECSIZE];
    while(dbread(p, tuple)){
        char pbuffer[MAXATTR][MAXNAME];
        splitattrs(tuple, pbuffer);
        char resultbuffer[MAXATTR][MAXNAME];
        for(int i = 0; i < numofattr; i++){
            int pindex = findattr(p, attnames[i]);
            if(pindex >= 0)
                strncpy(resultbuffer[i], pbuffer[pindex], MAXNAME-1);
        }
        char output[RECSIZE];
        output[0] = 0;
        joinattrs(resultbuffer, numofattr, output);

        int duplicate = 0;
        dbreset(result);
        char checktuple[RECSIZE];
        while(dbread(result, checktuple))
            if(strcmp(checktuple, output) == 0){ duplicate = 1; break; }
        if(!duplicate) dbwrite(result, output);
    }
}

void selection(){
    char p[MAXNAME], result[MAXNAME];
    int numofcond;
    readtoken(p, sizeof(p));
    readtoken(result, sizeof(result));
    readint(&numofcond);

    char attnames[MAXATTR][MAXNAME];
    char operators[MAXATTR][MAXNAME];
    char vals[MAXATTR][MAXNAME];
    for(int i = 0; i < numofcond; i++){
        readtoken(attnames[i], sizeof(attnames[i]));
        readtoken(operators[i], sizeof(operators[i]));
        readtoken(vals[i], sizeof(vals[i]));
    }

    catalog_t *relation1 = findname(p);
    if(!relation1) return;                          //null guard

    derivedrel(result, relation1->attsize, 1);
    copycolumns(p, result);

    dbreset(p);
    char tuple[RECSIZE];
    while(dbread(p, tuple)){
        char attrs[MAXATTR][MAXNAME];
        int numattr = splitattrs(tuple, attrs);
        int found = 1;

        for(int i = 0; i < numofcond && found; i++){
            int index = findattr(p, attnames[i]);
            if(index < 0 || index >= numattr){ found = 0; break; }

            int domain = 0;
            for(int j = 0; j < columnsize; j++)
                if(strcmp(columns[j].relname, p) == 0 && strcmp(columns[j].attname, attnames[i]) == 0){
                    domain = columns[j].attdomain;
                    break;
                }

            int val = 0;
            if(domain == 1){
                int attribute = atoi(attrs[index]);
                int value = atoi(vals[i]);
                val = (attribute > value) ? 1 : (attribute < value) ? -1 : 0;
            } else {
                val = strcmp(attrs[index], vals[i]);
            }

            if     (strcmp(operators[i], "==") == 0 && val == 0) found = 1;
            else if(strcmp(operators[i], "!=") == 0 && val != 0) found = 1;
            else if(strcmp(operators[i], ">")  == 0 && val >  0) found = 1;
            else if(strcmp(operators[i], ">=") == 0 && val >= 0) found = 1;
            else if(strcmp(operators[i], "<")  == 0 && val <  0) found = 1;
            else if(strcmp(operators[i], "<=") == 0 && val <= 0) found = 1;
            else found = 0;
        }
        if(found) dbwrite(result, tuple);
    }
}

int isjoinattr(char *attname, char joinedattributes[][MAXNAME], int numofattr) { //function to check if the attribute is join
    for (int i = 0; i < numofattr; i++)                 //for all the attributes in join relation
        if (strcmp(attname, joinedattributes[i]) == 0)  //if the attributes match
            return 1;                                   //return 1 for join
    return 0;                                           //else return 0 for non-join
}

void naturaljoin(){                                     //create a new derived relation r which is the natural join of the relation p and q
    char p[MAXNAME];
    char q[MAXNAME];
    char result[MAXNAME]; 
    int numofattr;
    readtoken(p, sizeof(p));                            //read two relations, result name and number of join attrs
    readtoken(q, sizeof(q));
    readtoken(result, sizeof(result));
    readint(&numofattr);

    catalog_t *relation1 = findname(p);                 //find relation rel1 in catalog
    if(!relation1){
        return;
    }

    char joinedattributes[MAXATTR][MAXNAME];

    for(int i = 0; i < numofattr; i++)                  //loop through all attributes
        readtoken(joinedattributes[i], sizeof(joinedattributes[i]));

    int numofjoinattr = relation1->attsize;             //start by counting attributes of rel1

    for(int i = 0; i < columnsize; i++)
        if(strcmp(columns[i].relname, q) == 0 && isjoinattr(columns[i].attname, joinedattributes, numofattr) == 0)
            numofjoinattr++;

    int pcatindex = catalogindex(p);                    //save BEFORE derivedrel changes catalog
    int qcatindex = catalogindex(q);                    //save BEFORE derivedrel changes catalog

    derivedrel(result, numofjoinattr, 1);               //create derived relation
    copycolumns(p, result);                             //add all of rel1 columns to result first

    int position = relation1->attsize;
    int cpysize = columnsize;
    for(int i = 0; i < cpysize; i++){
        if(strcmp(columns[i].relname, q) == 0 && isjoinattr(columns[i].attname, joinedattributes, numofattr) == 0){
            column_t clmn = columns[i];
            strcpy(clmn.relname, result);
            clmn.attposition = position++;
            columns[columnsize++] = clmn;
        }
    }

    int cpysize2 = columnsize;                          //snapshot before join loop

    char ptuple[RECSIZE];
    currslot[pcatindex] = 0;                            //reset p using saved index
    
    while(dbread(p, ptuple)){                           //for each tuple in rel1
        char pbuffer[MAXATTR][MAXNAME];
        splitattrs(ptuple, pbuffer);

        char qtuple[RECSIZE];
        currslot[qcatindex] = 0;                        //reset q using saved index
        while(dbread(q, qtuple)){                       //for each tuple in rel2
            char qbuffer[MAXATTR][MAXNAME];
            splitattrs(qtuple, qbuffer);

            int match = 1;
            for(int k = 0; k < numofattr && match; k++){
                int pindex = findattr(p, joinedattributes[k]);
                int qindex = findattr(q, joinedattributes[k]);
                if(strcmp(pbuffer[pindex], qbuffer[qindex]) != 0)
                    match = 0;
            }

            if(!match){
                continue;
            }

            char resultbuffer[MAXATTR][MAXNAME];
            int col = 0;
            for(int k = 0; k < relation1->attsize; k++)
                strncpy(resultbuffer[col++], pbuffer[k], MAXNAME-1);

            for(int i = 0; i < cpysize2; i++)
                if(strcmp(columns[i].relname, q) == 0 && isjoinattr(columns[i].attname, joinedattributes, numofattr) == 0)
                    strncpy(resultbuffer[col++], qbuffer[columns[i].attposition], MAXNAME-1);

            char output[RECSIZE];
            output[0] = 0;
            joinattrs(resultbuffer, numofjoinattr, output);
            dbwrite(result, output);
        }
    }
}

// void naturaljoin() {                                    //create a new derived relation r which is the natural join of the relation p and q
//     char p[MAXNAME];
//     char q[MAXNAME];
//     char result[MAXNAME]; 
//     int numofattr;
//     readtoken(p, sizeof(p));                            //read two relations, result name and number of join attrs
//     readtoken(q, sizeof(q));
//     readtoken(result, sizeof(result));
//     readint(&numofattr);

//     catalog_t *relation1 = findname(p);                 //find relation rel1 in catalog

//     char joinedattributes[MAXATTR][MAXNAME];

//     for (int i = 0; i < numofattr; i++)                 //loop through all attributes
//         readtoken(joinedattributes[i], sizeof(joinedattributes[i])); //read each join attribute name into the buffer

//     int numofjoinattr = relation1->attsize;             //start by counting attributes of rel1

//     for (int i = 0; i < columnsize; i++){
//         if (strcmp(columns[i].relname, q) == 0 && isjoinattr(columns[i].attname, joinedattributes, numofattr) == 0) //if the relation name match and the attributes in rel2 are non-joint
//             numofjoinattr++;                            //add count to join attrs
//     }
    
//     derivedrel(result, numofjoinattr, 1);               //create derived relation - result with correct number of attrs
//     copycolumns(p, result);                             //add all of rel1 columns to result first

//     int position = relation1->attsize;                  //next available position after rel1 columns in the result relation
//     int cpysize = columnsize;                           //copy column size as it changes when adding columns
//     for (int i = 0; i < cpysize; i++) {                 //add all non-join columns from rel2
//         if (strcmp(columns[i].relname, q) == 0 && isjoinattr(columns[i].attname, joinedattributes, numofattr) == 0) { //if the relation name match and the attributes in rel2 are non-joint
//             column_t clmn = columns[i];                 //copy the column entry
//             strcpy(clmn.relname, result);               //update relation name to result
//             clmn.attposition = position++;              //set position to continue after rel1 columns
//             columns[columnsize++] = clmn;               //add to columns array
//         }
//     }

//     int cpysize2 = columnsize;                          //snapshot columnsize before join loop - prevents result columns from interfering

//     char ptuple[RECSIZE];
//     dbreset(p);                                         //reset scan to start of rel1
//     while (dbread(p, ptuple)) {                         //for each tuple in rel1
//         char pbuffer[MAXATTR][MAXNAME];
//         splitattrs(ptuple, pbuffer);                    //split rel1 tuple into attrs

//         char qtuple[RECSIZE];
//         dbreset(q);                                     //reset rel2 scan for each new rel1 tuple
//         while (dbread(q, qtuple)) {                     //for each tuple in rel2
//             char qbuffer[MAXATTR][MAXNAME];
//             splitattrs(qtuple, qbuffer);                //split rel2 tuple into attrs

//             int match = 1;
//             for (int k = 0; k < numofattr && match; k++) { //check through all the join attributes 
//                 int pindex = findattr(p, joinedattributes[k]); //find join attr position in rel1
//                 int qindex = findattr(q, joinedattributes[k]); //find join attr position in rel2
                
//                 if (strcmp(pbuffer[pindex], qbuffer[qindex]) != 0) //if attributes in relations differ - no match 
//                     match = 0; 
//             }

//             if (!match) 
//                 continue;                               //if no matching attributes skip 

//             char resultbuffer[MAXATTR][MAXNAME];
//             int col = 0;
//             for (int k = 0; k < relation1->attsize; k++) //add all attrs from rel1 to result buffer
//                 strncpy(resultbuffer[col++], pbuffer[k], MAXNAME-1);

//             for (int i = 0; i < cpysize2; i++){         //use cpysize2 not columnsize - only scan q's original columns
//                 if (strcmp(columns[i].relname, q) == 0 && isjoinattr(columns[i].attname, joinedattributes, numofattr) == 0) //if the relation name match and the attributes in rel2 are non-joint
//                     strncpy(resultbuffer[col++], qbuffer[columns[i].attposition], MAXNAME-1); //add to result buffer
//             }

//             char output[RECSIZE]; 
//             output[0] = 0;                              //clear output buffer
//             joinattrs(resultbuffer, numofjoinattr, output); //join result attr into tuple string
//             dbwrite(result, output);                    //write joined tuple to disk
//         }
//     }
// }

#ifndef SERVER_BUILD
int main(){
    disksetup();
    char command[8];
    while(readtoken(command, sizeof(command))){
        if     (strcmp(command, "CR") == 0) create();
        else if(strcmp(command, "DE") == 0) delete_func();
        else if(strcmp(command, "IN") == 0) insert();
        else if(strcmp(command, "RM") == 0) remove_func();
        else if(strcmp(command, "UP") == 0) update();
        else if(strcmp(command, "PR") == 0) print();
        else if(strcmp(command, "UN") == 0) union_func();
        else if(strcmp(command, "DF") == 0) difference();
        else if(strcmp(command, "PJ") == 0) projection();
        else if(strcmp(command, "SL") == 0) selection();
        else if(strcmp(command, "NJ") == 0) naturaljoin();
    }
    return 0;
}
#endif

// int main(){
//     disksetup();
//     char command[8];

//     while(readtoken(command, sizeof(command))){

//         if(strcmp(command, "CR") == 0)
//             create();

//         else if(strcmp(command, "DE") == 0)
//             delete_func();

//         else if(strcmp(command, "IN") == 0)
//             insert();

//         else if(strcmp(command, "RM") == 0)
//             remove_func();

//         else if(strcmp(command, "UP") == 0)
//             update();

//         else if(strcmp(command, "PR") == 0)
//             print();

//         else if(strcmp(command, "UN") == 0)
//             union_func();

//         else if(strcmp(command, "DF") == 0)
//             difference();

//         else if(strcmp(command, "PJ") == 0)
//             projection();

//         else if(strcmp(command, "SL") == 0) 
//             selection();

//         else if(strcmp(command, "NJ") == 0)
//             naturaljoin();
//     }
//     return 0;
// }
