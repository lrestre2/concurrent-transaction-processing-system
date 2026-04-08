# CPSC-375 Assignment 6: Concurrent Transaction Processing System

**Authors:** Aleksandra Postolov, Liu Restrepo Sanabria  
**Date:** 2026-04-07

## Files

- `server.c`: Multithreaded server with Strict 2PL concurrency control
- `client.c`: Transaction processing client
- `mydb.c`: Relational database management system
- `mydb.h`: Header file with constants and function prototypes
- `Makefile`: Build configuration

## Compilation

```bash
make clean
make
```

## Execution
```bash
./server data.in
```

The server forks 4 client processes automatically. Each client reads its assigned transactions (T11-T15, T21-T25, ...) from data.in and executes them concurrently.

## Cleanup
```bash
make clean
make cleandb
```