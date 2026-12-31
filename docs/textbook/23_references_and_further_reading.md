# 23. References and further reading

What to read, in which order, and what each has to do with Slate. The titles are cited from my knowledge of the literature, not looked up again for this book; check year and page before you cite them yourself.

## 23.1 If you read only five

1. **Mohan, C. et al.: ARIES: A Transaction Recovery Method Supporting Fine-Granularity Locking and Partial Rollbacks Using Write-Ahead Logging.** ACM TODS 17(1), 1992. Long; read sections 1 to 6. → chapters 13, 14
2. **Hellerstein, J., Stonebraker, M., Hamilton, J.: Architecture of a Database System.** Foundations and Trends in Databases 1(2), 2007. The best overview there is. → chapter 2
3. **O'Neil, E., O'Neil, P., Weikum, G.: The LRU-K Page Replacement Algorithm for Database Disk Buffering.** SIGMOD 1993. → chapter 7
4. **Graefe, G.: Modern B-Tree Techniques.** Foundations and Trends in Databases 3(4), 2011. → chapter 8
5. **Leis, V. et al.: How Good Are Query Optimizers, Really?** PVLDB 9(3), 2015. Why statistics matter more than cost formulas. → chapter 11

## 23.2 Books

| Book | For |
|---|---|
| Petrov, A.: *Database Internals*. O'Reilly, 2019 | Pages, B-trees, logs. Closest to this book |
| Kleppmann, M.: *Designing Data-Intensive Applications*. O'Reilly, 2017 | Isolation, replication, the wider view |
| Silberschatz, A., Korth, H., Sudarshan, S.: *Database System Concepts*. 7th ed., 2019 | The textbook |
| Ramakrishnan, R., Gehrke, J.: *Database Management Systems*. 3rd ed., 2003 | Good on B+ trees and recovery |
| Gray, J., Reuter, A.: *Transaction Processing: Concepts and Techniques*. 1992 | Everything on locks and logs, thorough |
| Weikum, G., Vossen, G.: *Transactional Information Systems*. 2001 | The theory with proofs |
| Bernstein, P., Hadzilacos, V., Goodman, N.: *Concurrency Control and Recovery in Database Systems*. 1987 | The classic; free from the authors |
| Williams, A.: *C++ Concurrency in Action*. 2nd ed., 2019 | Chapter 5 of this book, at length |
| Meyers, S.: *Effective Modern C++*. 2014 | Moving, smart pointers |
| Bryant, R., O'Hallaron, D.: *Computer Systems: A Programmer's Perspective*. 3rd ed., 2015 | Memory, caches, files |
| Nystrom, R.: *Crafting Interpreters*. 2021 | Lexer, Pratt parser |

## 23.3 By chapter

**Concurrency (5)**
- Lamport, L.: How to Make a Multiprocessor Computer That Correctly Executes Multiprocess Programs. IEEE Trans. Computers, 1979. *Defines sequential consistency.*
- Michael, M.: Hazard Pointers: Safe Memory Reclamation for Lock-Free Objects. IEEE TPDS, 2004.
- Coffman, E., Elphick, M., Shoshani, A.: System Deadlocks. ACM Computing Surveys, 1971. *The four conditions.*
- Boehm, H.-J., Adve, S.: Foundations of the C++ Concurrency Memory Model. PLDI 2008.

**Storage and pool (6, 7)**
- Crotty, A., Leis, V., Pavlo, A.: Are You Sure You Want to Use MMAP in Your Database Management System? CIDR 2022.
- Megiddo, N., Modha, D.: ARC: A Self-Tuning, Low Overhead Replacement Cache. FAST 2003.
- Johnson, T., Shasha, D.: 2Q: A Low Overhead High Performance Buffer Management Replacement Algorithm. VLDB 1994.
- Leis, V. et al.: LeanStore: In-Memory Data Management Beyond Main Memory. ICDE 2018.
- Stonebraker, M.: Operating System Support for Database Management. CACM, 1981.
- Pillai, T. et al.: All File Systems Are Not Created Equal: On the Complexity of Crafting Crash-Consistent Applications. OSDI 2014.
- Rebello, A. et al.: Can Applications Recover from fsync Failures? USENIX ATC 2020.

**Indexes (8)**
- Bayer, R., McCreight, E.: Organization and Maintenance of Large Ordered Indexes. Acta Informatica, 1972.
- Comer, D.: The Ubiquitous B-Tree. ACM Computing Surveys, 1979.
- Lehman, P., Yao, S. B.: Efficient Locking for Concurrent Operations on B-Trees. ACM TODS, 1981. *The B-link tree.*
- Leis, V. et al.: The ART of Practical Synchronization. DaMoN 2016. *Optimistic lock coupling.*
- O'Neil, P. et al.: The Log-Structured Merge-Tree (LSM-Tree). Acta Informatica, 1996.

**Languages (9)**
- Pratt, V.: Top Down Operator Precedence. POPL 1973.

**Execution and optimisation (10, 11)**
- Selinger, P. et al.: Access Path Selection in a Relational Database Management System. SIGMOD 1979. *Cost-based optimisation begins here.*
- Graefe, G.: Volcano: An Extensible and Parallel Query Evaluation System. IEEE TKDE, 1994.
- Graefe, G.: Query Evaluation Techniques for Large Databases. ACM Computing Surveys, 1993.
- Boncz, P., Zukowski, M., Nes, N.: MonetDB/X100: Hyper-Pipelining Query Execution. CIDR 2005. *Vectorised execution.*
- Neumann, T.: Efficiently Compiling Efficient Query Plans for Modern Hardware. PVLDB, 2011.
- Neumann, T., Kemper, A.: Unnesting Arbitrary Queries. BTW 2015.

**Transactions (12)**
- Eswaran, K. et al.: The Notions of Consistency and Predicate Locks in a Database System. CACM, 1976. *Two-phase locking and phantoms.*
- Gray, J. et al.: Granularity of Locks and Degrees of Consistency in a Shared Data Base. 1976. *Intention locks.*
- Berenson, H. et al.: A Critique of ANSI SQL Isolation Levels. SIGMOD 1995.
- Cahill, M., Röhm, U., Fekete, A.: Serializable Isolation for Snapshot Databases. SIGMOD 2008.
- Wu, Y. et al.: An Empirical Evaluation of In-Memory Multi-Version Concurrency Control. PVLDB, 2017.

**Log and recovery (13, 14)**
- DeWitt, D. et al.: Implementation Techniques for Main Memory Database Systems. SIGMOD 1984. *Group commit.*
- Johnson, R. et al.: Aether: A Scalable Approach to Logging. PVLDB, 2010. *Releasing locks before the sync.*
- Mohan, C., Levine, F.: ARIES/IM: An Efficient and High Concurrency Index Management Method Using Write-Ahead Logging. SIGMOD 1992.

**Testing (15)**
- Rigger, M., Su, Z.: Finding Bugs in Database Systems via Query Partitioning. OOPSLA 2020. *Ternary logic partitioning.*
- Kingsbury, K., Alvaro, P.: Elle: Inferring Isolation Anomalies from Experimental Observations. PVLDB, 2020.

## 23.4 Documentation

| | |
|---|---|
| SQLite: *Atomic Commit In SQLite*, *Write-Ahead Logging*, *Database File Format* | sqlite.org; exemplary, and the closest relative |
| PostgreSQL: chapters on MVCC, WAL and *Database Physical Storage* | postgresql.org/docs |
| PostgreSQL source: `src/backend/access/nbtree/README`, `src/backend/access/transam/README` | How others document such decisions |
| cppreference: `std::memory_order`, lifetime, strict aliasing | en.cppreference.com |
| Apple: manual page `fcntl(2)`, section on `F_FULLFSYNC` | `man 2 fcntl` |

## 23.5 Courses

- **CMU 15-445/645, Database Systems.** Lectures are public. Its exercise system BusTub has the same parts as Slate: pool, B+ tree, executor, transactions. Useful for comparison.
- **CMU 15-721, Advanced Database Systems.** Reading list for level 4.
- **MIT 6.5830** (formerly 6.830).

## 23.6 Inside this repository

| | |
|---|---|
| `docs/adr/` | The decisions with their reasons |
| `docs/history/` | Mistakes and what they taught; start with `BUG-multirow-varchar.md` |
| `docs/design/` | The plan. Not what was built |
| `docs/COMPLETENESS.md` | What works |
