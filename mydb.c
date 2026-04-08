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

/* slot structure inside a disk block: holds one tuple or is empty */
typedef struct slot {
    char flag;                  /* 0 = empty slot, 1 = slot contains a tuple */
    char tuple[RECSIZE];        /* actual tuple data (63 bytes) */
} slot_t;

/* buffer for one data block (4 slots) */
slot_t datablk[BLKFAC];         

/* bitmap array indicating which disk blocks are allocated or free */
char bitmapblk[DISKSIZE];       

/* simulated disk (256 blocks of 256 bytes each) */
char disk[DISKSIZE][BLKSIZE];                    

/* catalog array */
catalog_t catalog[MAXRELATIONS];

/* columns array */
column_t columns[MAXRELATIONS * MAXATTR];

/* current number of entries in the catalog array */
int catalogsize = 0;

/* current number of entries in the columns array */
int columnsize = 0;

/* current scan position for each relation during sequential reads */
int currslot[MAXRELATIONS];

/* read one token from input (stdin or mydb_input). also skeeps whitespace */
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

/* read an integer from input and store it in val. returns 1 on success */
static int readint(int *val){
    char token[20];
    if(!readtoken(token, sizeof(token)))    //if no token read
        return 0;                           //return 0
    *val = atoi(token);                     //else convert from char to int and store int in val
    return 1;
}

/* read a single character from input. returns 1 on success */
static int readchar(char *val){               
    char token[20];
    if (!readtoken(token, sizeof(token)))   
        return 0;                          
    *val = token[0];                       
    return 1;
}

/* read 256 bytes from disk block into buffer */
void diskread(int blocknum, char *buffer) {
    for (int i = 0; i < BLKSIZE; i++)       
        buffer[i] = disk[blocknum][i];      
}

/* write 256 bytes from buffer to disk block */
void diskwrite(int blocknum, char *buffer) {
    for (int i = 0; i < BLKSIZE; i++)       
        disk[blocknum][i] = buffer[i];      
}

/* find and allocate a free disk block using the bitmap. returns block number or -1 */
int allocateblock() {                       
    /* find the next free block in bitmap and mark it occupied */
    for (int i = 3; i < DISKSIZE; i++)    
        if (!bitmapblk[i]) {              
            bitmapblk[i] = 1;             
            return i;                     
        }
    /* disk fully occupied */
    return -1;
}

/* compute hash value for a tuple's primary key. returns bucket number (0 to BLKMAX-1) */
int hashkey(char *tuple) {
    int sum = 0;
    for(int i = 0; tuple[i] != ' ' && tuple[i] != 0; i ++)  
        sum += tuple[i];                   
    return sum % BLKMAX;
}

/* initialise the disk. mark blocks 0,1,2 as allocated (bitmap, catalog, columns headers) */
void disksetup() {                        
    bitmapblk[0] = bitmapblk[1] = bitmapblk[2] = 1;
}

/* search catalog for relation by name. returns pointer to catalog entry or NULL */
catalog_t* findname(char *name){            
    for(int i = 0; i < catalogsize; i ++) {
        /* if the parameter name matches name from catalog, return that entry */
        if (strcmp(catalog[i].relname, name) == 0)  
            return &catalog[i];
    }
    return NULL;
}

/* search catalog for relation by name. returns index or -1 if not found */
int catalogindex(char *name) {             
    for (int i = 0; i < catalogsize; i++){ 
        /* if the parameter name matches name from catalog, return its index */
        if (strcmp(catalog[i].relname, name) == 0)  
            return i;                       
    }
    return -1;
}

/* load the header block of a relation into the provided buffer */
void dbopen(char *relname, char *headerbuffer) {    
    catalog_t *relation = findname(relname);        
    diskread(relation->relptr, headerbuffer);       
}

/* allocate disk blocks for a new relation (header + data + overflow blocks) */
void dbcreate(char *relname, char *headerbuffer) {
    int header = allocateblock();                  
    diskwrite(header, headerbuffer);               

    for (int i = 0; i < BLKMAX + OVBLKMAX; i++)     
        allocateblock();

    catalog_t *relation = findname(relname);        
    relation->relptr = header;                      
}

/* reset the sequential scan position for a relation to the beginning */
void dbreset(char *relname) {
    int index = catalogindex(relname);              //get index of relation
    if (index >= 0)
        currslot[index] = 0;                        //reset position of the pointer to start of relation
}

/* read the next tuple during a sequential scan. returns 1 if tuple read, 0 if EOF */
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

/* write a tuple at the end of a derived relation (heap file organisation) */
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

/* compare a tuple's key with a given key. returns 1 if keys match */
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

/* retrieve a tuple by its primary key using hash lookup. returns slot number or 0 */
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

/* insert a tuple into a base relation using hash file organisation */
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

/* update an existing tuple at the specified slot */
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

/* delete a tuple at the specified slot. marks slot as empty */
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

/* flush the header block of a relation back to disk */
void dbclose(char *relname) {                               //function flushes the data buffer if it contains any tuple
    catalog_t *relation = findname(relname);                //find the relation by name
    char buffer[BLKSIZE];                                   //allocate buffer
    memset(buffer, 0, BLKSIZE);                             //clear all the slots in buffer

    for (int i = 0; i < (int)sizeof(catalog_t); i++)        //copy the catalog into buffer so we don's lose the whole db ???
        buffer[i] = ((char *)relation)[i];          
    diskwrite(relation->relptr, buffer);                    //write the buffer to disk  
}

/* delete an entire relation. frees all its disk blocks and removes from catalog */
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

/* split a tuple string into individual attribute values */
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

/* join attribute values into a single tuple string with spaces between values */
void joinattrs(char buffer[][MAXNAME], int numofattr, char *tuple) { //function to join attributes into tuples
    tuple[0] = 0;                                   //clear tuple string before joining
    for (int i = 0; i < numofattr; i++) {           //for all the attributes in the buffer
        if (i > 0)                                  //except the first one
            strcat(tuple, " ");                     //add space before each word 
        strncat(tuple, buffer[i], MAXNAME-1);       //add current attribute to the tuple
    }
}

/* find the position index of an attribute in a relation. returns index or -1 */
int findattr(char *relname, char *attname) {        //find index of attribute in a relation
    for (int i = 0; i < columnsize; i++)            //loop through the whole column
        if (strcmp(columns[i].relname, relname) == 0 && strcmp(columns[i].attname, attname) == 0) //if the relation and attribute name match the one in column
            return columns[i].attposition;          //return position of attribute
    return -1;                                      //not found
}

/* read one tuple from input and format it as a space-separated string */
void readtuple(char *relname, char *tuple) {        //read one tuple from input into string
    catalog_t *relation = findname(relname);        //finds the relation by name
    
    /* NULL check */
    if (!relation) {
        printf("ERROR: readtuple - relation '%s' not found\n", relname);
        tuple[0] = '\0';
        return;
    }

    char buffer[MAXATTR][MAXNAME];                  //allocate buffer
    for (int i = 0; i < relation->attsize; i++)     //for all the attributes in the relation 
        readtoken(buffer[i], sizeof(buffer[i]));    //read each attribute into buffer
    tuple[0] = 0;                                   //clear tuple string
    joinattrs(buffer, relation->attsize, tuple);    //call joinattrs to join attributes into one tuple
}

/* CR command: create a new base relation with specified attributes and key */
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

        // Before adding, check if this column already exists
        int already_exists = 0;
        for (int k = 0; k < columnsize; k++) {
            if (strcmp(columns[k].relname, r) == 0 && 
                strcmp(columns[k].attname, name) == 0) {
                already_exists = 1;
                break;
            }
        }
        if (!already_exists) {
            columns[columnsize++] = clmn;
        }
    }
}

/* DE command: delete a relation and free all its resources */
void delete_func(){
    char r[MAXNAME];
    readtoken(r, sizeof(r));
    dbdelete(r);                //dbclose removed - not needed without durability
}

/* IN command: insert n tuples into a base relation (checks key uniqueness) */
void insert() {                                     //insert given n tuples in the base relation named r
    char r[MAXNAME];
    int n;                                          
    readtoken(r, sizeof(r));                        //read relation name and number of tuples to insert from input
    readint(&n);

    /* NULL check in relname */
    catalog_t *relation = findname(r);
    if(!relation) {
        printf("ERROR: insert - relation '%s' not found\n");
        return;
    }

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

/* RM command: remove n tuples from a base relation by their primary keys */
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

/* UP command: update n existing tuples (key fields cannot be modified) */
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

/* PR command: print the entire relation with column headers */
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

/* create a derived relation (used by SL, PJ, UN, DF, NJ operations) */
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

/* copy column definitions from source relation to destination derived relation */
void copycolumns(char *source, char *destination){
    catalog_t *relation = findname(source);
    if(!relation) return;                           //null guard - source may have been deleted
    int numofattrs = relation->attsize;
    for(int i = 0; i < numofattrs; i++){
        for(int j = 0; j < columnsize; j++){
            if(strcmp(columns[j].relname, source) == 0 && columns[j].attposition == i){
                column_t clmn = columns[j];
                strcpy(clmn.relname, destination);

                // Check if this column already exists for destination
                int already_exists = 0;
                for (int k = 0; k < columnsize; k++) {
                    if (strcmp(columns[k].relname, destination) == 0 && 
                        strcmp(columns[k].attname, clmn.attname) == 0) {
                        already_exists = 1;
                        break;
                    }
                }
                if (!already_exists) {
                    columns[columnsize++] = clmn;
                }
                break;
            }
        }
    }
}

/* check if an attribute is one of the join attributes. returns 1 if yes */
int isjoinattr(char *attname, char joinedattributes[][MAXNAME], int numofattr) { //function to check if the attribute is join
    for (int i = 0; i < numofattr; i++)                 //for all the attributes in join relation
        if (strcmp(attname, joinedattributes[i]) == 0)  //if the attributes match
            return 1;                                   //return 1 for join
    return 0;                                           //else return 0 for non-join
}

/* UN command: create derived relation as union of p and q (suppresses duplicates) */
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

/* DF command: create derived relation as set difference p minus q */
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

/* PJ command: create derived relation as projection on specified attributes */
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

/* SL command: create derived relation as selection satisfying all conditions */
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

/* NJ command - create derived relation as natural join on common attributes */
void naturaljoin(){
    char p[MAXNAME];
    char q[MAXNAME];
    char result[MAXNAME]; 
    int numofattr;
    readtoken(p, sizeof(p));
    readtoken(q, sizeof(q));
    readtoken(result, sizeof(result));
    readint(&numofattr);

    catalog_t *relation1 = findname(p);
    if(!relation1) return;

    char joinedattributes[MAXATTR][MAXNAME];
    for(int i = 0; i < numofattr; i++)
        readtoken(joinedattributes[i], sizeof(joinedattributes[i]));

    int numofjoinattr = relation1->attsize;
    for(int i = 0; i < columnsize; i++)
        if(strcmp(columns[i].relname, q) == 0 && isjoinattr(columns[i].attname, joinedattributes, numofattr) == 0)
            numofjoinattr++;

    int pcatindex = catalogindex(p);
    int qcatindex = catalogindex(q);

    // Only create if doesn't exist
    catalog_t *existing = findname(result);
    if (existing == NULL) {
        derivedrel(result, numofjoinattr, 1);
        copycolumns(p, result);
    }

    int position = relation1->attsize;
    int cpysize = columnsize;
    
    // Add columns from q (with bounds check)
    for(int i = 0; i < cpysize; i++){
        if(strcmp(columns[i].relname, q) == 0 && isjoinattr(columns[i].attname, joinedattributes, numofattr) == 0){
            // Check if we have space
            if (columnsize >= 500) {
                printf("ERROR: Column array full, skipping column addition\n");
                continue;
            }
            
            column_t clmn = columns[i];
            strcpy(clmn.relname, result);
            clmn.attposition = position++;
            
            // Check for duplicate
            int already_exists = 0;
            for(int j = 0; j < columnsize; j++) {
                if(strcmp(columns[j].relname, result) == 0 && 
                   strcmp(columns[j].attname, clmn.attname) == 0) {
                    already_exists = 1;
                    break;
                }
            }
            if (!already_exists && existing == NULL) {
                columns[columnsize++] = clmn;
            }
        }
    }

    int cpysize2 = columnsize;

    char ptuple[RECSIZE];
    currslot[pcatindex] = 0;
    
    while(dbread(p, ptuple)){
        char pbuffer[MAXATTR][MAXNAME];
        splitattrs(ptuple, pbuffer);

        char qtuple[RECSIZE];
        currslot[qcatindex] = 0;
        while(dbread(q, qtuple)){
            char qbuffer[MAXATTR][MAXNAME];
            splitattrs(qtuple, qbuffer);

            int match = 1;
            for(int k = 0; k < numofattr && match; k++){
                int pindex = findattr(p, joinedattributes[k]);
                int qindex = findattr(q, joinedattributes[k]);
                if(strcmp(pbuffer[pindex], qbuffer[qindex]) != 0)
                    match = 0;
            }

            if(!match) continue;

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

/* standalone entry point. only used when compiling mydb alone (not with server) */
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