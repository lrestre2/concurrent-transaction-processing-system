/* mydb.h - header file for database layer */
/* DO NOT SUBMIT THIS */
#ifndef MYDB_H
#define MYDB_H

#define BLKSIZE  256
#define DISKSIZE 256

/* Read BLKSIZE bytes from disk block blocknum into buffer */
void diskread(int blocknum, char *buffer);

/* Write BLKSIZE bytes from buffer to disk block blocknum */
void diskwrite(int blocknum, char *buffer);

#endif