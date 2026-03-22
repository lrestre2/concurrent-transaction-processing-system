#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RECSIZE 63              //each tuple has 63 bytes (64 - 1 for flag)
#define BLKSIZE 256             //each disk block has 256 bytes
#define BLKFAC 4                //each block has 4 slots/tuples
#define DISKSIZE 256            //disk has 256 blocks
#define BLKMAX 16               //relation can have max 16 blocks
#define OVBLKMAX 4              //relations can have max 4 overflow blocks

#define MAXATTR 16              //max 16 attributes for relation
#define MAXNAME 9               //8 chars + \0
#define MAXRELATIONS 16

typedef struct slot{            //slot inside disk block
    char flag;                  //0 - slot empty, 1 - slot full
    char tuple[RECSIZE];        //63 bytes
} slot_t;

slot_t datablk[BLKFAC];         //each datablock has 4 slots
char bitmapblk[DISKSIZE];       //tells if certain block is in use
char disk[DISKSIZE][BLKSIZE];                    

typedef struct {                //catalog to hold metadata - one entry per relation
    char relname[MAXNAME];
    int kind;                   //0-base, 1-derived
    int attsize;
    int keysize;
    int relsize;                //number of tuples stored
    int relptr;                 //pointer to the header
} catalog_t;

typedef struct {                //column to metadata - hold one entry per attribute 
    char relname[MAXNAME];
    char attname[MAXNAME];
    int attdomain;              //0-string, 1-int
    int attposition;
} column_t;

catalog_t catalog[MAXRELATIONS];
column_t columns[MAXRELATIONS * MAXATTR];

int catalogsize = 0;
int columnsize = 0;

int currslot[MAXRELATIONS];

void diskread(int blocknum, char *buffer) {
    for (int i = 0; i < BLKSIZE; i++)
        buffer[i] = disk[blocknum][i];
}

void diskwrite(int blocknum, char *buffer) {
    for (int i = 0; i < BLKSIZE; i++)
        disk[blocknum][i] = buffer[i];
}

int allocate_block() {                      //find the next free block in bitmap and mark it occupied
    for (int i = 3; i < DISKSIZE; i++)
        if (!bitmapblk[i]) {
            bitmapblk[i] = 1; 
            return i;
        }
    return -1;                              //disk fully occupied
}

int hashkey(char *tuple) {
    int sum = 0;
    for(int i = 0; tuple[i] != ' ' && tuple[i] != 0; i ++)
        sum += tuple[i];                    //sum up all the characters and mod by 16
    return sum % BLKMAX;
}

void disksetup() {                          //set up the disk
    bitmapblk[0] = bitmapblk[1] = bitmapblk[2] = 1; //allocate bits 0, 1, 2 for bitmap, catalog and column header
}

catalog_t* findname(char *name){       //find the relation in the catalog by name

    for(int i = 0; i < catalogsize; i ++) {
        if (strcmp(catalog[i].relname, name) == 0)
            return &catalog[i];
    }
    return NULL;
}

int catalogindex(char *name) {         //finds the relation by name and returns its index
    for (int i = 0; i < catalogsize; i++){
        if (strcmp(catalog[i].relname, name) == 0)
            return i;
    }
    return -1;
}

void dbopen(char *relname, char *headerbuffer) { //load header block into buffer
    catalog_t *relation = findname(relname);   //finds the relation by name
    diskread(relation->relptr, headerbuffer);   //reads header block from disk into buffer
}

void dbcreate(char *relname, char *headerbuffer) {
    int header = allocate_block();              //find free block and mark it used
    diskwrite(header, headerbuffer);            //write header buffer to the block

    for (int i = 0; i < BLKMAX + OVBLKMAX; i++) //allocate blocks for tuples + for overflow
        allocate_block();

    catalog_t *relation = findname(relname);   //find the relation by name
    relation->relptr = header;                  //make relation's ptr point to the header
}

void dbreset(char *relname) {
    int index = catalogindex(relname);  // get index of relation
    if (index >= 0)
        currslot[index] = 0;            // reset position to start
}

int dbread(char *relname, char *tuple) {    //read the next tuple into empty buffer 
    currslot[MAXRELATIONS];                       //the current slot 

    int index = catalogindex(relname);     //get the index of the current relation 
    catalog_t *relation = &catalog[index];  //get the pointer to the relation at the specified index

    int total;
    if(relation->kind == 0)
        total = BLKMAX + OVBLKMAX;          //if kind is 0 it's a base - it has max blocks + overflow
    else
        total = BLKMAX;                     //if kind is 1 it's a deriived - it has just max blocks
    
    int totalslots = total * BLKFAC;        //the total number of slots that need to be scanned 

    while (currslot[index] < totalslots) {  //for every slot in every block
        int blocknum = currslot[index] / BLKFAC;  //to get block number we divide the currslot by the number of slots in the block
        int slotnum = currslot[index] % BLKFAC;  //to get slot number we mod the currslot by the number of slots in the block
        currslot[index]++;                  //move to the next slot

        char buffer[BLKSIZE];               //allocate buffer
        diskread(relation->relptr + 1 + blocknum, buffer); //read the block into buffer (data starts at relprt+1 + the specific block num)
        slot_t *slots = (slot_t *)buffer;   //cast in order to use .flag

        if (slots[slotnum].flag) {         //if the slot at the specifc slot num has flag 1 = occupied
            strncpy(tuple, slots[slotnum].tuple, RECSIZE-1);   //copy the tuple into buffer
            return 1;                       //return 1 if tuple is found
        }
    }
    return 0;                               //return 0 when not found    
}



int dbwrite(char *relname, char *tuple) {   //writes the tuple into relation
    catalog_t *relation = findname(relname);   //find the relation by name
    char buffer[BLKSIZE];                   //allocate buffer

    for (int index = 0; index < BLKMAX; index++) {  //look for empty slot in all blocks
        int blocknum = relation->relptr + 1 + index;   //get the block number - data starts at relptr + 1 + the index of the block
        diskread(blocknum, buffer);                 //read the block from disk into buffer
        slot_t *slots = (slot_t *)buffer;    

        for (int i = 0; i < BLKFAC; i++) {          //go through all the slots in the block
            if (!slots[i].flag) {                   //if the slot has flag 0 = empty
                slots[i].flag = 1;                  //mark occupied
                strncpy(slots[i].tuple, tuple, RECSIZE-1);  //copy the tuple into the slot 
                diskwrite(blocknum, buffer);        //save the change back to disk
                relation->relsize++;                //increase the size of the relation
                return 1;                           //return 1 if tuple was inserted
            }
        }
    }
    return 0;                                       //else tuple not inserted
}

int keyhit(char *existingtuple, char *key) {
    int len = strlen(key);
    return strncmp(existingtuple, key, len) == 0;
}

int dbget(char *relname, char *tuple) {             //function retrieves the tuple with the given key
    catalog_t *relation = findname(relname);   //find the relation by name
    int hash = hashkey(tuple);                     //get the key with hash function
    int blocknum = relation->relptr + 1 + hash;     //get the block number - starts at relptr + 1 + the hashed key
    char buffer[BLKSIZE];                           //allocate buffer
    diskread(blocknum, buffer);                     //read the block from disk into buffer
    slot_t *slots = (slot_t *)buffer;               
 
    for (int i = 0; i < BLKFAC; i++) {              //go through all the slots in the block
        if (slots[i].flag && keyhit(slots[i].tuple, tuple)) { //if the slot is occupied and the keys match
            strncpy(tuple, slots[i].tuple, RECSIZE-1);  //copy the tuple into the slot
            return i + 1;                           //return the slot - eg slot 0 returns 1
        }
    }

    for (int j = 0; j < OVBLKMAX; j++) {         //if tuple not found in the block check overflow blocks
        blocknum = relation->relptr + 1 + BLKMAX + j; //overflow blocks start after blkmax blocks
        diskread(blocknum, buffer);             //read the overflow block into buffer
        slots = (slot_t *)buffer;

        for (int i = 0; i < BLKFAC; i++) {     //for every slot in the block
            if (slots[i].flag && keyhit(slots[i].tuple, tuple)) {   //if the slot is occupied and the keys match
                strncpy(tuple, slots[i].tuple, RECSIZE-1);  //copy the tuple into the slot
                return i + 1;                   //return the slot
            }
        }
    }
    return 0;
}

void dbput(char *relname, char *tuple) {        //function computes the hash value of the tuple
    catalog_t *relation = findname(relname);   //find the relation by name
    int hash = hashkey(tuple);                     //get the key with hash function
    int blocknum = relation->relptr + 1 + hash;     //get the block number - starts at relptr + 1 + the hashed key
    char buffer[BLKSIZE];                           //allocate buffer
    diskread(blocknum, buffer);                     //read the block from disk into buffer
    slot_t *slots = (slot_t *)buffer;               

    for (int i = 0; i < BLKFAC; i++) {              //go through all the slots in the block
        if (!slots[i].flag) {                       //if the slot has flag 0 - empty
            slots[i].flag = 1;                      //mark the slot as used
            strncpy(slots[i].tuple, tuple, RECSIZE-1);  //copy the tuple into the slot
            diskwrite(blocknum, buffer);            //save the modified block to the disk
            relation->relsize++;                    //increase the size of relation
            return;
        }
    }
  
    for (int j = 0; j < OVBLKMAX; j++) {         //if tuple not found in the block check overflow blocks
        blocknum = relation->relptr + 1 + BLKMAX + j; //overflow blocks start after blkmax blocks
        diskread(blocknum, buffer);             //read the overflow block into buffer
        slots = (slot_t *)buffer;

        for (int i = 0; i < BLKFAC; i++) {              //go through all the slots in the block
            if (!slots[i].flag) {                       //if the slot has flag 0 - empty
                slots[i].flag = 1;                      //mark the slot as used
                strncpy(slots[i].tuple, tuple, RECSIZE-1);  //copy the tuple into the slot
                diskwrite(blocknum, buffer);            //save the modified block to the disk
                relation->relsize++;                    //increase the size of relation
                return;
            }
        }
    }
}
 
void dbupdate(char *relname, int slotnum, char *tuple) {    //updates the tuple stored in the specified slot and flushes the data buffer
    catalog_t *relation = findname(relname);               //find relation by name
    int blocknum = relation->relptr + 1 + hashkey(tuple);  //data starts at relprt+1 + the key
    char buffer[BLKSIZE];                                   //allocate buffer

    diskread(blocknum, buffer);                             //read block from disk into buffer
    slot_t *slots = (slot_t *)buffer;                       //cast to slot_t to get .tuple
    strncpy(slots[slotnum - 1].tuple, tuple, RECSIZE-1);    //write the tuple into the slot (-1 because dbget)
    diskwrite(blocknum, buffer);                            //write the modified disk back to disk
}
 
void dbremove(char *relname, int slotnum, char *tuple) {    //function assumes that the appropriate block is already read into the buffer using dbget(). It deletes the tuple stored in the specified slot and flushes the data buffer.
    catalog_t *relation = findname(relname);               //finds the relation by name
    int blocknum = relation->relptr + 1 + hashkey(tuple);  //data starts at relprt+1 + the key
    char buffer[BLKSIZE];                                   //allocate buffer
    diskread(blocknum, buffer);                             //read block from disk into buffer
    slot_t *slots = (slot_t *)buffer;                       //cast to slot_t to get .tuple
    slots[slotnum-1].flag = 0;                              //set the flag to 0 - empty
    diskwrite(blocknum, buffer);                            //write the modified disk back to disk
    relation->relsize--;                                    //decrease the size of relation
}   


void dbclose(char *relname) {                       //function flushes the data buffer if it contains any tuple
    catalog_t *relation = findname(relname);   //find the relation by name
    char buffer[BLKSIZE];                           //allocate buffer
    for (int i = 0; i < BLKSIZE; i++)               //go through all the blocks
        buffer[i] = 0;                              //clear all the slots

    for (int i = 0; i < (int)sizeof(catalog_t); i++)  //copy the catalog into buffer so we don's lose the whole db
        buffer[i] = ((char *)relation)[i];          
    diskwrite(relation->relptr, buffer);            //write the buffer to disk
}

void dbdelete(char *relname) {                      //function is used to delete a relation
    for (int i = 0; i < catalogsize; i++) {         //go through the whole catalog
        if (strcmp(catalog[i].relname, relname) == 0) {        //if the name matches relation
            int headerblock = catalog[i].relptr;    //save header block
            int total;
            if(catalog[i].kind == 0)                //if base relation
                total = BLKMAX + OVBLKMAX;          //total blocks are usual block + overflow
            else
                total = BLKMAX;                     //if derived just usual blocks

            for (int i = 0; i <= total; i++){       //free the blocks
                bitmapblk[headerblock + i] = 0; 
            }

            int index = 0;
            for (int j = 0; j < columnsize; j++)    //for all the columns 
                if (strcmp(columns[j].relname, relname) != 0)  //if the name doesn't match relation
                    columns[index++] = columns[j];     //keep the column
            columnsize = index;                     //update column size to new size

            for (int j = i; j < catalogsize - 1; j++)
                catalog[j] = catalog[j+1];     //shift each entry one position left
            
            catalogsize--;                      //reduce the count
            
            return;
        }
    }
}


void create(){                  //for CR command

    char r[MAXNAME];            //relation
    int n;                      //number of attributes
    int k;                      //primary key

    scanf("%s %d %d",r,&n,&k);  //scan from input

    catalog_t ctlog;            //create catalog entry
    strcpy(ctlog.relname, r);          //assign the values to catalog entry
    ctlog.kind = 0; 
    ctlog.attsize = n; 
    ctlog.keysize = k; 
    ctlog.relsize = 0; 
    ctlog.relptr = -1;

    catalog[catalogsize++] = ctlog;       //add the entry to catalog and increase the size

    char buffer[BLKSIZE];               //allocate buffer
    dbcreate(r, buffer);                //allocate disk blocks

    for(int i = 0; i < n; i++){         //go through each attribute
        char name[MAXNAME];
        char domain;

        scanf("%s %c", name, &domain);  //read the name and domain for relation from input

        column_t clmn;                  //create column entry

        strcpy(clmn.relname, r);
        strcpy(clmn.attname, name);
        if(domain == 'I')               //if "I" the integer else string
            clmn.attdomain = 1;
        else 
            clmn.attdomain = 0;
        clmn.attposition = i;         

        columns[columnsize++] = clmn;      //add the entry to column and increase the size
    }
}

int splitattrs(char *tuple, char buffer[][MAXNAME]) {
    char temp[RECSIZE];                   //allocate buffer
    strncpy(temp, tuple, RECSIZE-1);      //copy tuple into buffer
    int n = 0;
    char *token = strtok(temp, " ");      //tokenize the tuple with space
    while (token && n < MAXATTR) {
        strncpy(buffer[n++], token, MAXNAME-1); //copy the token into buffer
        token = strtok(NULL, " ");
    }
    return n;                               //return number of attributes
}

void joinattrs(char buffer[][MAXNAME], int numofattr, char *tuple) {    //helper function to join attributes into tuples
    tuple[0] = 0;                               //clear buffer before joining
    for (int i = 0; i < numofattr; i++) {
        if (i > 0) 
            strcat(tuple, " ");                 //add space before each word 
        strncat(tuple, buffer[i], MAXNAME-1);   //add current word to the final tuple
    }
}

int findattr(char *relname, char *attname) {    // find index of attribute in a relation
    for (int i = 0; i < columnsize; i++)
        if (strcmp(columns[i].relname, relname) == 0 &&
            strcmp(columns[i].attname, attname) == 0)
            return columns[i].attposition;     // return position
    return -1;                                 // not found
}

void readtuple(char *r, char *tuple) {      // read one tuple from input into string
    catalog_t *relation = findname(r);
    char buffer[MAXATTR][MAXNAME];
    for (int j = 0; j < relation->attsize; j++)
        scanf("%s", buffer[j]);
    tuple[0] = 0;
    joinattrs(buffer, relation->attsize, tuple);
}

void insert() {
    char r[MAXNAME];
    int n;
    scanf("%s %d", r, &n);              //read relation name and number of tuples to insert from input

    for (int i = 0; i < n; i++) {       //for each tuple
        char tuple[RECSIZE];            //create tuple 
        readtuple(r, tuple);            //join attributes into a tuple

        char copy[RECSIZE];
        strncpy(copy, tuple, RECSIZE-1);    //copy for dbget since it overwrites
        if (dbget(r, copy)) {               //check if key already exists
            printf("Duplicated key\n");
            continue;                       //skip if duplicate
        }
        dbput(r, tuple);                    //insert current tuple into relation
    }
}

void remove_func() {                             //for RM command
    char r[MAXNAME];                        
    int n;
    scanf("%s %d", r, &n);                  //read relation name and number of tuples to insert from input

    for (int i = 0; i < n; i++) {           //for each tuple
        char key[MAXNAME];                  
        scanf("%s", key);                   //get the key for the tuple

        char tuple[RECSIZE];                //create tuple buffer
        strncpy(tuple, key, MAXNAME-1);     //copy key into the tuple so it's the same size 

        int slot = dbget(r, tuple);         //find the slot in the relation based on the tuple key
        if (!slot) {                        //check if key exists
            printf("Key not found\n");
            continue;                       //skip if not found
        }
        dbremove(r, slot, tuple);           //delete the tuple at the slot
    }
}

void update() {                             //for UP command
    char r[MAXNAME];
    int n;  
    scanf("%s %d", r, &n);                  //read relation name and number of tuples to insert from input

    for (int i = 0; i < n; i++) {           //for each tuple
        char tuple[RECSIZE];                //create tuple buffer
        readtuple(r, tuple);  //join attributes into a tuple

        char exstuple[RECSIZE];               //for dbget to store the existing tuple
        strncpy(exstuple, tuple, RECSIZE-1);  //copy the tuple key into the exstuple

        int slot = dbget(r, exstuple);        //find the slot in the relation based on the key
        if (!slot) {                        //check if key exists
            printf("Key not found\n");
            continue;                       //skip if not found
        }
        dbupdate(r, slot, tuple);             //update the slot with new tuple
    }
}


void print() {
    char r[MAXNAME];
    scanf("%s", r);                             //scan the relation name from input

    catalog_t *relation = findname(r);         //find the name of the relation in the catalog
    int numofattrs = relation->attsize;     //get the number of attributes in the column            

    printf("%s\n", r);                          //print the relation name
    for (int i = 0; i < numofattrs; i++) {      //for each attribute    
        for (int j = 0; j < columnsize; j++) {
            if (strcmp(columns[j].relname, r) == 0 && columns[j].attposition == i) {     
                if (i > 0)                              //print space
                    printf(" ");
                printf("%s", columns[j].attname);        //print the attribute name at index i in the column
                break;
            }
        }
    }
    printf("\n");

    dbreset(r);                            //reset the scan position to 0
    char tuple[RECSIZE];        
    while (dbread(r, tuple)) {                  //read all the tuples in the relation
        char buffer[MAXATTR][MAXNAME];
        int splittuple = splitattrs(tuple, buffer); //split the attributes in tuple

        for (int k = 0; k < splittuple; k++) {  //for each of the attributes
            if (k > 0) 
                printf(" ");                    //print space before each attribute
            printf("%s", buffer[k]);            //print each attribute
        }
        printf("\n");
    }
}

void delete_func() {                                 //for DE command
    char r[MAXNAME];
    scanf("%s", r);                             //scan the relation name from input
    dbclose(r);                         //flush header to disk before deleting
    dbdelete(r);                                //delete the relation
}

void reorder(char *source, char *destination, char srcattr[][MAXNAME], char output[][MAXNAME], int n) {
    for (int i = 0; i < n; i++) {          // for each attr in dst order
        for (int j = 0; j < columnsize; j++) {
            if (strcmp(columns[j].relname, destination) == 0 && columns[j].attposition == i) {
                int sourceindex = findattr(source, columns[j].attname); // find same attr in src
                if (sourceindex >= 0) 
                    strncpy(output[i], srcattr[sourceindex], MAXNAME-1);
                break;
            }
        }
    }
}

void derivedrel(char *name, int numofattrs, int kind) {
    catalog_t ctlog;                                //create catalog entry
    strcpy(ctlog.relname, name);                    //set relation name
    ctlog.kind = kind;                              //set kind
    ctlog.attsize = numofattrs;                     //set number of attributes
    ctlog.keysize = numofattrs;                     //for derived all attrs form the key
    ctlog.relsize = 0;                              //no tuples yet
    ctlog.relptr = -1;                              //no block yet
    catalog[catalogsize++] = ctlog;                 //add to catalog
    char buffer[BLKSIZE];                           //allocate buffer
    dbcreate(name, buffer);                         //allocate disk blocks
}

void copycolumns(char *source, char *destination) {
    catalog_t *relation = findname(source);              //find source relation
    int numofattrs = relation->attsize;               //get number of attributes
    for (int i = 0; i < numofattrs; i++) {          //for each attribute position
        for (int j = 0; j < columnsize; j++) {      //find the column at that position
            if (strcmp(columns[j].relname, source) == 0 && columns[j].attposition == i) {
                column_t clmn = columns[j];         //copy the column entry
                strcpy(clmn.relname, destination);          //update relation name to destination
                columns[columnsize++] = clmn;       //add to columns array
                break;
            }
        }
    }
}

void union_func() {                                 //for UN command
    char rel1[MAXNAME];                         //first relation 
    char rel2[MAXNAME];                         //second relation 
    char result[MAXNAME];                       //resulting relation
    scanf("%s %s %s", rel1, rel2, result);      //read the two relations and result name

    catalog_t *relation1 = findname(rel1);                  //find first relation in catalog
    derivedrel(result, relation1->attsize, 1);               //create result relation with same number of attrs as first relation
    copycolumns(rel1, result);                           //copy first relation's columns to result

    dbreset(rel1);                                //reset scan to start of first relation
    char tuple[RECSIZE];
    while (dbread(rel1, tuple))                        //read each tuple from first relation
        dbwrite(result, tuple);                          //write to result relation

    dbreset(rel2);                                //reset scan to start of second relation
    while (dbread(rel2, tuple)) {                      //read each tuple from second relation
        char rel2buffer[MAXATTR][MAXNAME];
        splitattrs(tuple, rel2buffer);                      //split 2nd relation tuple into attributes

        char rel1buffer[MAXATTR][MAXNAME];
        for (int i = 0; i < relation1->attsize; i++) {  //for each attribute in first relation
            for (int j = 0; j < columnsize; j++) {  //search through all columns to find attr at position i
                if (strcmp(columns[j].relname, rel1) == 0 && columns[j].attposition == i) {
                    int rel2position = findattr(rel2, columns[j].attname);  //find the same attribute name in 2nd relation
                    if (rel2position >= 0) strncpy(rel1buffer[i], rel2buffer[rel2position], MAXNAME-1); //copy 2nd relations value into 1st relation position
                    break;
                }
            }
        }
        char output[RECSIZE]; 
        output[0] = 0;              //clear output buffer
        joinattrs(rel1buffer, relation1->attsize, output);           //join updated fields back into tuple string
        char temp[RECSIZE]; 
        strncpy(temp, output, RECSIZE-1);                       //copy for dbget since it overwrites the buffer
        if (!dbget(result, temp)) 
            dbwrite(result, output);        //only add if not already in result
    }
}

void difference() {                                 //for DF command
    char rel1[MAXNAME];                         //first relation 
    char rel2[MAXNAME];                         //second relation 
    char result[MAXNAME];                       //resulting relation
    scanf("%s %s %s", rel1, rel2, result);      //read the two relations and result name

    catalog_t *relation1 = findname(rel1);                  //find 1st relation in catalog
    catalog_t *relation2 = findname(rel2);                  //find 2nd relation in catalog
    derivedrel(result, relation1->attsize, 1);               //create result relation with same number of attrs as first relation
    copycolumns(rel1, result);                           //copy first relation's columns to result

    dbreset(rel1);                                //reset scan to start of first relation
    char tuple[RECSIZE];
    while (dbread(rel1, tuple)) {                      //for each tuple in 1st relation
        char rel1buffer[MAXATTR][MAXNAME];
        splitattrs(tuple, rel1buffer);                      //split tuple into attributes

        char rel2buffer[MAXATTR][MAXNAME];
        for (int i = 0; i < relation2->attsize; i++) {  //for each attribute index in 2nd relation
            for (int j = 0; j < columnsize; j++) {  //find attr at position i
                if (strcmp(columns[j].relname, rel2) == 0 && columns[j].attposition == i) {
                    int rel1index = findattr(rel1, columns[j].attname);  //find same attr in rel1
                    if (rel1index >= 0) strncpy(rel2buffer[i], rel1buffer[rel1index], MAXNAME-1); //copy 1st relation value into 2nd relations position
                    break;
                }
            }
        }
        char output[RECSIZE]; 
        output[0] = 0;               //clear buffer for tuple of rel2
        joinattrs(rel2buffer, relation2->attsize, output);           //join reordered attributes into tuple string
        if (!dbget(rel2, output))                          //if this tuple does not exist in 2nd relation
            dbwrite(result, tuple);                      //add the original tuple from rel1 to result
    }
}

void projection() {                                 //for PJ command
    char rel1[MAXNAME];
    char result[MAXNAME]; 
    int numofattr;
    scanf("%s %s %d", rel1, result, &numofattr);      //read 1st relation, result name and number of attributes
    char attnames[MAXATTR][MAXNAME];
    for (int i = 0; i < numofattr; i++) 
        scanf("%s", attnames[i]); //read each attribute name to keep

    derivedrel(result, numofattr, 1);               //create result with numofattr attributes

    for (int i = 0; i < numofattr; i++) {                   //for each attribute to project
        for (int j = 0; j < columnsize; j++) {      //find it in rel1 columns
            if (strcmp(columns[j].relname, rel1) == 0 && strcmp(columns[j].attname, attnames[i]) == 0) {
                column_t clmn = columns[j];         //copy the column entry
                strcpy(clmn.relname, result);       //update the relation name to result
                clmn.attposition = i;               //set new position in result
                columns[columnsize++] = clmn;       //add to columns array
                break;
            }
        }
    }

    dbreset(rel1);                                //reset scan to start of rel1
    char tuple[RECSIZE];
    while (dbread(rel1, tuple)) {                      //for each tuple in rel1
        char rel1buffer[MAXATTR][MAXNAME];
        splitattrs(tuple, rel1buffer);                 //split tuple into attributes

        char resultbuffer[MAXATTR][MAXNAME];
        for (int i = 0; i < numofattr; i++) {              //for each projected attribute
            int rel1index = findattr(rel1, attnames[i]);      //find the position in rel1
            if (rel1index >= 0) strncpy(resultbuffer[i], rel1buffer[rel1index], MAXNAME-1); //copy the value into result attributes
        }
        char output[RECSIZE]; 
        output[0] = 0;             //clear output buffer
        joinattrs(resultbuffer, numofattr, output);                      //join projected fields into tuple string
        char temp[RECSIZE]; strncpy(temp, output, RECSIZE-1); //copy for dbget since it overwrites the buffer
        if (!dbget(result, temp)) 
        dbwrite(result, output);        //only add if not already in result 
    }
}

void selection() {                                  //for SL command
    char rel1[MAXNAME];
    char result[MAXNAME]; 
    int numofcond;
    scanf("%s %s %d", rel1, result, &numofcond);                   //read relation, result name and number of conditions
    char attnames[MAXATTR][MAXNAME];
    char operators[MAXATTR][4];
    char vals[MAXATTR][MAXNAME];

    for (int i = 0; i < numofcond; i++)
        scanf("%s %s %s", attnames[i], operators[i], vals[i]);     //read each condition - attr op value

    catalog_t *relation1 = findname(rel1);                  //find relation in catalog
    derivedrel(result, relation1->attsize, 1);               //create result with numofattr attributes
    copycolumns(rel1, result);                              //copy rel1 columns to result

    dbreset(rel1);                                //reset scan to start of rel1
    char tuple[RECSIZE];
    while (dbread(rel1, tuple)) {                      //for each tuple in rel1
        char attrs[MAXATTR][MAXNAME];
        splitattrs(tuple, attrs);                  //split tuple into attributes

        int found = 1;
        for (int i = 0; i < numofcond && found; i++) {         //check each condition if fail stop 
            int pos = findattr(rel1, attnames[i]);     //find position of attribute
            if (pos < 0){
                found = 0; 
                break;                              //attribute not found in relation
            }     

            int domain = 0;
            for (int j = 0; j < columnsize; j++)    //find the domain of the attribute
                if (strcmp(columns[j].relname, rel1) == 0 && strcmp(columns[j].attname, attnames[i]) == 0){ 
                    domain = columns[j].attdomain; 
                    break; 
                }

            int val;
            if (domain == 1) {                         //if int 
                int a = atoi(attrs[pos]); 
                int b = atoi(vals[i]);                  //convert to int
                if(a > b)
                    val = 1;
                else if(a < b)           
                    val = -1;
                else 
                    val = 0;
            } 
            else val = strcmp(attrs[pos], vals[i]); //compare strings

            if(!strcmp(operators[i],"==")) 
                found = (val == 0);                 //equal
            else if(!strcmp(operators[i],"!=")) 
                found = (val != 0);                 //not equal
            else if(!strcmp(operators[i],">"))  
                found = (val > 0);                  //greater than
            else if(!strcmp(operators[i],">=")) 
                found = (val >= 0);                 //greater or equal
            else if(!strcmp(operators[i],"<"))  
                found = (val < 0);                  //less than
            else if(!strcmp(operators[i],"<=")) 
                found = (val <= 0);                 //less or equal
        }
        if(found) 
            dbwrite(result, tuple);                  //if tuple passes all conditions add to result
    }
}

void naturaljoin() {                                //for NJ command
    char rel1[MAXNAME];
    char rel2[MAXNAME];
    char result[MAXNAME]; 
    int numofattr;
    scanf("%s %s %s %d", rel1, rel2, result, &numofattr);             //read two relations, result name and number of join attrs
    char joinattributes[MAXATTR][MAXNAME];

    for (int i = 0; i < numofattr; i++) 
        scanf("%s", joinattributes[i]); //read each join attribute name

    catalog_t *relation1 = findname(rel1);                  //find relation rel1 in catalog
    catalog_t *relation2 = findname(rel2);                  //find relation rel2 in catalog

    int numofjoinattr = relation1->attsize;                         //start result with all rel1 attributes
    for (int i = 0; i < relation2->attsize; i++) {      //count how many non-join attrs rel2 adds
        for (int j = 0; j < columnsize; j++) {
            if (strcmp(columns[j].relname, rel2) == 0 && columns[j].attposition == i) {
                int isjoin = 0;
                for (int k = 0; k < numofattr; k++)         //check if this attr is a join attr
                    if (!strcmp(columns[j].attname, joinattributes[k])) 
                        isjoin = 1;
                if (!isjoin) 
                    numofjoinattr++;                  //if not a join attr add to count
                break;
            }
        }
    }

    derivedrel(result, numofjoinattr, 1);                          //create result with correct number of attrs
    copycolumns(rel1, result);                              //add all of rel1 columns to result first

    int position = relation1->attsize;                        //next available position after rel1 columns
    for (int i = 0; i < relation2->attsize; i++) {      //add non-join columns from rel2
        for (int j = 0; j < columnsize; j++) {
            if (strcmp(columns[j].relname, rel2) == 0 && columns[j].attposition == i) {
                int isjoin = 0;
                for (int k = 0; k < numofattr; k++){         //check if this is a join attr
                    if (!strcmp(columns[j].attname, joinattributes[k])) 
                        isjoin = 1;
                }
                if (!isjoin) {                      //only add if not join attr
                    column_t clmn = columns[j];     //copy the column entry
                    strcpy(clmn.relname, result);        //update relation name to result
                    clmn.attposition = position++;       //set position after rel1 columns
                    columns[columnsize++] = clmn;   //add to columns array
                }
                break;
            }
        }
    }

    char rel1tuple[RECSIZE];
    dbreset(rel1);                                //reset scan to start of rel1
    while (dbread(rel1, rel1tuple)) {                     //for each tuple in rel1
        char rel1buffer[MAXATTR][MAXNAME];
        splitattrs(rel1tuple, rel1buffer);                     //split rel1 tuple into attrs

        char rel2tuple[RECSIZE];
        dbreset(rel2);                            //reset rel2 scan for each new rel1 tuple
        while (dbread(rel2, rel2tuple)) {                 //for each tuple in rel2
            char rel2buffer[MAXATTR][MAXNAME];
            splitattrs(rel2tuple, rel2buffer);                 //split rel2 tuple into attrs

            int match = 1;
            for (int k = 0; k < numofattr && match; k++) { //check all join attributes match
                int rel1index = findattr(rel1, joinattributes[k]);    //find join attr position in rel1
                int rel2index = findattr(rel2, joinattributes[k]);    //find join attr position in rel2
                if (rel1index < 0 || rel2index < 0 || strcmp(rel1buffer[rel1index], rel2buffer[rel2index]) != 0) 
                    match = 0; //values differ - no match 
            }
            if (!match) continue;                   //skip rel2 tuple if join attrs don't match

            char resultbuffer[MAXATTR][MAXNAME]; 
            int col = 0;
            for (int k = 0; k < relation1->attsize; k++)     //add all rel1 attrs to result
                strncpy(resultbuffer[col++], rel1buffer[k], MAXNAME-1);
            for (int k = 0; k < relation2->attsize; k++) {   //add non-join rel2 attrs to result
                int isjoin = 0;
                for (int j = 0; j < columnsize; j++)
                    if (strcmp(columns[j].relname,rel2) == 0 && columns[j].attposition == k) {
                        for (int m = 0; m < numofattr; m++){      //check if this rel2 attr is a join attr
                            if (!strcmp(columns[j].attname,joinattributes[m])) 
                                isjoin=1;
                        }
                        break;
                    }
                if (!isjoin)
                    strncpy(resultbuffer[col++], rel2buffer[k], MAXNAME-1); //only add non-join fields
            }
            char output[RECSIZE]; 
            output[0] = 0;          //clear output buffer
            joinattrs(resultbuffer, numofjoinattr, output);                  //join result attr into tuple string
            dbwrite(result, output);                         //write joined tuple to result relation
        }
    }
}

int main(){
    disksetup();
    char command[8];

    while(scanf("%s",command) != EOF){

        if(strcmp(command, "CR") == 0)
            create();

        else if(strcmp(command, "DE") == 0)
            delete_func();

        else if(strcmp(command, "IN") == 0)
            insert();

        else if(strcmp(command, "RM") == 0)
            remove_func();

        else if(strcmp(command, "UP") == 0)
            update();

        else if(strcmp(command, "PR") == 0)
            print();

        else if(strcmp(command, "UN") == 0)
            union_func();

        else if(strcmp(command, "DF") == 0)
            difference();

        else if(strcmp(command, "PJ") == 0)
            projection();

        else if(strcmp(command, "SL") == 0) 
            selection();

        else if(strcmp(command, "NJ") == 0)
            naturaljoin();
    }
    return 0;
}