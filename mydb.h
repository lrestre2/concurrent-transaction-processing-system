#ifndef MYDB_H
#define MYDB_H

#define RECSIZE 63                       
#define BLKSIZE 256               
#define BLKFAC 4                 
#define DISKSIZE 256              
#define BLKMAX 16            
#define OVBLKMAX 4     
#define MAXATTR 16   
#define MAXNAME 9            
#define MAXRELATIONS 16     

extern FILE *mydb_input;

typedef struct{
    char relname[MAXNAME];
    int kind;                           
    int attsize;                            
    int keysize;                              
    int relsize;                         
    int relptr;                            
} catalog_t;

typedef struct{
    char relname[MAXNAME];
    char attname[MAXNAME];
    int attdomain;                             
    int attposition;                          
} column_t;

extern catalog_t catalog[MAXRELATIONS];
extern column_t columns[MAXRELATIONS * MAXATTR];
extern int catalogsize;
extern int columnsize;
extern int currslot[MAXRELATIONS];

void diskread(int blocknum, char *buffer);
void diskwrite(int blocknum, char *buffer);
int allocateblock(void);
int hashkey(char *tuple);
void disksetup(void);

catalog_t *findname(char *name);
int catalogindex(char *name);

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

int splitattrs(char *tuple, char buffer[][MAXNAME]);
void joinattrs(char buffer[][MAXNAME], int numofattr, char *tuple);
int findattr(char *relname, char *attname);
int keyhit(char *existingtuple, char *key, int keysize);
void derivedrel(char *name, int numofattrs, int kind);
void copycolumns(char *source, char *destination);
int isjoinattr(char *attname, char joinedattributes[][MAXNAME], int numofattr);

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