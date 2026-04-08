/**
 * mydb.h
 * 
 * CPSC-375 ASSIGNMENT 6
 * Aleksandra Postolov, Liu Restrepo Sanabria
 * 2026-04-06
 * 
 * Header file for the relational database management system.
 * Defines constants for disk storage (block size, record size),
 * data structures for the catalog and column dictionary tables,
 * and function prototypes for all database operations including
 * disk I/O, relation access primitives, and DDL/DML commands.
 */

#ifndef MYDB_H
#define MYDB_H

/* record size in bytes */
#define RECSIZE 63

/* disk block size in bytes */
#define BLKSIZE 256

/* blocking factor, number of tuples per block (256 / 64 = 4) */
#define BLKFAC 4

/* total number of disk blocks in the simulated disk */
#define DISKSIZE 256

/* maximum number of data blocks per relation */
#define BLKMAX 16

/* maximum number of overflow blocks per base relation */
#define OVBLKMAX 4

/* maximum number of attributes per relation */
#define MAXATTR 16

/* maximum length of relation/attribute names (8 chars + null) */
#define MAXNAME 9

/* maximum number of relations that can exist concurrently */
#define MAXRELATIONS 16 

extern FILE *mydb_input;

/* catalog entry, which stores metadata for one relation */
typedef struct{
    char relname[MAXNAME];    /* name of the relation */
    int kind;                 /* 0 = base relation, 1 = derived relation */
    int attsize;              /* number of attributes in the relation */
    int keysize;              /* number of attributes in the primary key */
    int relsize;              /* current number of tuples in the relation */
    int relptr;               /* disk block number of the relation's header block */
} catalog_t;

/* column entry: stores metadata for one attribute of a relation */
typedef struct{
    char relname[MAXNAME];    /* name of the relation this attribute belongs to */
    char attname[MAXNAME];    /* name of the attribute */
    int attdomain;            /* 0 = string, 1 = integer */
    int attposition;          /* position of this attribute in the relation */
} column_t;

/* global catalog array: holds metadata for all relations */
extern catalog_t catalog[MAXRELATIONS];

/* global columns array: holds metadata for all attributes of all relations */
extern column_t columns[MAXRELATIONS * MAXATTR];

/* current number of entries in the catalog array */
extern int catalogsize;

/* current number of entries in the columns array */
extern int columnsize;

/* array for tracking scan position during sequential reads */
extern int currslot[MAXRELATIONS];

/* disk I/O functions */
void diskread(int blocknum, char *buffer);
void diskwrite(int blocknum, char *buffer);
int allocateblock(void);
int hashkey(char *tuple);
void disksetup(void);

/* dictionary lookup functions */
catalog_t *findname(char *name);
int catalogindex(char *name);

/* relation access primitives */
void dbopen(char *relname, char *headerbuffer);
void dbcreate(char *relname, char *headerbuffer);
void dbreset(char *relname);
int dbread(char *relname, char *tuple);
int dbwrite(char *relname, char *tuple);
int dbget(char *relname, char *tuple);
void dbput(char *relname, char *tuple);
void dbupdate(char *relname, int slotnum, char *tuple);
void dbremove(char *relname, int slotnum, char *tuple);
void dbclose(char *relname);
void dbdelete(char *relname);

/* tuple helper functions */
int splitattrs(char *tuple, char buffer[][MAXNAME]);
void joinattrs(char buffer[][MAXNAME], int numofattr, char *tuple);
int findattr(char *relname, char *attname);
int keyhit(char *existingtuple, char *key, int keysize);

/* derived relation helpers */
void derivedrel(char *name, int numofattrs, int kind);
void copycolumns(char *source, char *destination);
int isjoinattr(char *attname, char joinedattributes[][MAXNAME], int numofattr);

/* DDL and DML commands */
void create(void);
void delete_func(void);
void insert(void);
void remove_func(void);
void update(void);
void print(void);
void selection(void);
void projection(void);
void union_func(void);
void difference(void);
void naturaljoin(void);

#endif