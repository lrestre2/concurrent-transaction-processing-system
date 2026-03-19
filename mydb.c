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
        if(catalog[i].relname == name)
            return &catalog[i];
    }
    return NULL;
}

int catalogindex(char *name) {         //finds the relation by name and returns its index
    for (int i = 0; i < catalogsize; i++){
        if (catalog[i].relname == name)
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


int dbread(char *relname, char *tuple) {    //read the next tuple into empty buffer 
    int currslot[MAXRELATIONS];                       //the current slot 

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
        if (catalog[i].relname == relname) {        //if the name matches relation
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
                if (columns[j].relname != relname)  //if the name doesn't match relation
                    columns[index++] = columns[j];     //keep the column
            columnsize = index;                     //update column size to new size
            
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
    char buffer[RECSIZE];                   //allocate buffer
    strncpy(buffer, tuple, RECSIZE-1);      //copy tuple into buffer
    int n = 0;
    char *token = strtok(buffer, " ");      //tokenize the tuple with space
    while (token && n < MAXATTR) {
        strncpy(buffer[n++], token, MAXNAME-1); //copy the token into buffer
        token = strtok(NULL, " ");
    }
    return n;                               //return number of attributes
}

void joinattrs(char buffer[][MAXNAME], int numofattr, char *tuple) {    //helper function to join attributes into tuples
    for (int i = 0; i < numofattr; i++) {
        if (i > 0) 
            strcat(tuple, " ");                 //add space before each word 
        strncat(tuple, buffer[i], MAXNAME-1);   //add current word to the final tuple
    }
}

void insert() {
    char r[MAXNAME];
    int n;
    scanf("%s %d", r, &n);              //read relation name and number of tuples to insert from input

    catalog_t *relation = findname(r);
    int numofclms = relation->attsize;  //get the number of attributes in the relation

    for (int i = 0; i < n; i++) {       //for each tuple
        char buffer[MAXATTR][MAXNAME];  //intialise buffer    
        for (int j = 0; j < numofclms; j++) //for each attribute
            scanf("%s", buffer[j]);          //scan the attribute into buffer
        char tuple[RECSIZE];            //create tuple 
        joinattrs(buffer, numofclms, tuple);   //join attributes into a tuple
        dbput(r, tuple);                //insert current tuple into relation
    }
}

void remove() {                             //for RM command
    char r[MAXNAME];                        
    int n;
    scanf("%s %d", r, &n);                  //read relation name and number of tuples to insert from input

    for (int i = 0; i < n; i++) {           //for each tuple
        char key[MAXNAME];                  
        scanf("%s", key);                   //get the key for the tuple

        char tuple[RECSIZE];                //create tuple buffer
        strncpy(tuple, key, MAXNAME-1);     //copy key into the tuple so it's the same size 

        int slot = dbget(r, tuple);         //find the slot in the relation based on the tuple key
        dbremove(r, slot, tuple);           //delete the tuple at the slot
    }
}

void update() {                             //for UP command
    char r[MAXNAME];
    int n;  
    scanf("%s %d", r, &n);                  //read relation name and number of tuples to insert from input

    catalog_t *relation = findname(r);
    int numofclms = relation->attsize;   //get the number of attributes in the relation

    for (int i = 0; i < n; i++) {           //for each tuple
        char buffer[MAXATTR][MAXNAME];      //initialise buffer
        for (int j = 0; j < numofclms; j++) //for each attribute
            scanf("%s", buffer[j]);         //scan into buffer

        char tuple[RECSIZE];                //create tuple buffer
        joinattrs(buffer, numofclms, tuple);  //join attributes into a tuple

        char exstuple[RECSIZE];               //for dbget to store the existing tuple
        strncpy(exstuple, tuple, RECSIZE-1);  //copy the tuple key into the exstuple

        int slot = dbget(r, exstuple);        //find the slot in the relation based on the key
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

    dbread_reset(r);                            //reset the scan position to 0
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

void delete() {                                 //for DE command
    char r[MAXNAME];
    scanf("%s", r);                             //scan the relation name from input
    dbdelete(r);                                //delete the relation
}

int main(){
    disksetup();
    char command[8];

    while(scanf("%s",command) != EOF){

        if(command == "CR")
            create();

        else if(command == "DE")
            delete();

        else if(command == "IN")
            insert();

        else if(command == "RM")
            remove_func();

        else if(command == "PR")
            print();

        else if(command == "UN")
            union_func();

        else if(command == "DF")
            difference();

        else if(command == "PJ")
            projection();

        else if(command == "SL")
            selection();

        else if(command == "NJ")
            naturaljoin();
    }
    return 0;
}