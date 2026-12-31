# `src/concurrency/transaction_manager.h`

**Why it exists.** Beginning and ending a transaction touches log, locks and pages in an exact order. That order stands in one place. **Used by** the API. **Implemented in** [`transaction_manager.cpp`](transaction_manager.cpp.md).

### `TxnStats`

<!--facts-->**Where** [transaction_manager.h:34–39](../../../../../src/concurrency/transaction_manager.h#L34)<!--/facts-->

How many began, committed, aborted.

### `TransactionManager`

<!--facts-->**Where** [transaction_manager.h:41–113](../../../../../src/concurrency/transaction_manager.h#L41)<!--/facts-->

| Member | Purpose |
|---|---|
| `log_`, `locks_`, `pool_` | Not owned |
| `next_txn_id_` | Atomic counter |
| `shards_` | 16 parts of the table of open transactions |
| `index_undo_` | How to undo an index record, given by the engine, since this layer does not know the tree |

**Invariant.** A transaction is in the table from `Begin` until it is over. Only so can "is anything open?" be answered.

### `TransactionManager::Shard`

<!--facts-->**Where** [transaction_manager.h:105–108](../../../../../src/concurrency/transaction_manager.h#L105)<!--/facts-->

A mutex and a map, on 128 bytes of their own. Threads that begin small transactions rarely meet.

| Function | Defined | What it does |
|---|---|---|
| `TransactionManager::TransactionManager` | [transaction_manager.h:43–44](../../../../../src/concurrency/transaction_manager.h#L43) | Remembers its helpers. |
| `TransactionManager::set_index_undo` | [transaction_manager.h:70](../../../../../src/concurrency/transaction_manager.h#L70) | Sets the function above. |
| `TransactionManager::next_txn_id`, `TransactionManager::set_next_txn_id` | [transaction_manager.h:82–84](../../../../../src/concurrency/transaction_manager.h#L82), [transaction_manager.h:85–87](../../../../../src/concurrency/transaction_manager.h#L85) | The next number; persisted by the engine. |
| `TransactionManager::ShardOf` | [transaction_manager.h:110](../../../../../src/concurrency/transaction_manager.h#L110) | By number modulo 16. |
