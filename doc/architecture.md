# Architecture Overview

## Declarative QML layout

Bind geometry to the properties that determine it. For example, use
`TextMetrics.advanceWidth` for a label whose font changes with text scale.
Revision counters, tautologies and unused property reads used to force a
binding to run again are signs that a dependency is missing.

Prefer Qt positioners, layouts and views for variable-height rows and scroll
anchoring. Before summing child heights, computing row offsets or restoring
scroll positions manually, document the native limitation and add a regression
test that demonstrates it on an affected Qt version. For scrolling, track the
visible item's identity and viewport position across individual insertions.

## Concurrency and Session Ownership

The application owns one elastic `execution::ThreadPool`. All serialized work
runs on FIFO `execution::Strand` queues backed by that pool without dedicating
idle OS threads.

| Domain | Owner | Work |
| --- | --- | --- |
| Node lifecycle | `QmlInitExecutor` | `appInitMain()`, block clock subscription, `startShutdown()`, and `appShutdown()` |
| Normal node | `NodeSession` | Status, peers, bans, traffic sampling, dust fee, console scan aborts, and Core node notification handlers |
| Console RPC | `NodeSession` | Console RPC execution, long scans, and command listing |
| Wallet lifecycle | `NodeSession` | Wallet loader handler lifecycle, directory listing, load/create/restore/migrate |
| Signer discovery | `NodeSession` | Hardware signer enumeration without delaying normal node queries |
| Preferences | `PreferencesStore` | Serialized settings reads and writes (including `RuntimeNodeSettings` node calls tracked by `NodeSession`) |
| One per wallet | `WalletSession` | Wallet queries, mutations, signing, handlers, and off-GUI wallet teardown |

### GUI-Thread Session QObjects

`NodeSession` and `WalletSession` are `QObject`s created and destroyed on the
GUI thread. Each owns a private `std::shared_ptr<State>` containing its strands,
Core interface handle, notification mailbox, and lifecycle flags. Worker tasks
capture only `std::shared_ptr<State>`, so releasing the last worker reference
never destroys a session `QObject`.

Sessions expose named domains as `execution::Executor&` rather than
`execution::Strand&` so only the owning session can close them. Ordinary
submissions validate executor ownership and are rejected once the owning domain
or session begins closing.

### `AsyncTask` Policies

`execution::AsyncTask` coordinates GUI-thread admission, busy tracking, result
marshaling, and teardown across four `TaskPolicy` modes:

| Policy | Queuing / overlap | Cancellation & `stop()` semantics |
| --- | --- | --- |
| `RejectIfBusy` | Single-flight; rejects overlap while running | Accepted work runs to completion; callbacks are suppressed and discarded results are destroyed off-GUI |
| `CancelPrevious` | Single-flight; cancels active run and keeps only latest follow-up | Sets cooperative cancellation flag, drops pending follow-up, and discards stale results off-GUI |
| `Coalesce` | Single-flight; lets active run publish and keeps at most one trailing run | Sets cooperative cancellation flag, drops pending follow-up, and discards results off-GUI |
| `QueueAll` | Multi-flight; posts every accepted run directly to the underlying executor without a second queue in `AsyncTask` | Requires a serial executor (`Strand`) for FIFO execution and completion order. Accepted work runs to completion even after `cancel()`/`stop()`; callbacks are suppressed and discarded results are destroyed off-GUI |

### Shared data models and sessions

Follow the [shared data model rules](../architecture.md#shared-data-models)
when several models need the same backend facts. Tie each shared data model's
lifetime to the owner of the underlying resource, and run its backend reads
through the existing session and execution domain (for example, wallet-owned
data models live with `WalletQmlModel` and use the existing `WalletSession`
and wallet strand). Workers read Core and return values; the GUI thread
publishes changes before notifying consumers. A strand orders this
application's operations, but separate Core queries can still observe
intervening changes.

Connect consumers before starting reads. If one data model depends on another,
handle both the first load and later changes, including recovery after an
initial failure. Stop timers and tasks when the owner closes and discard late
results. Reopening the resource starts with fresh state.

### Wallet Background Rescans

Long-running interrupted-import recovery rescans are owned by `WalletSession`
and run directly on the elastic `ThreadPool` (off `WalletSession`'s serialized
strand) so normal wallet UI queries remain responsive and multiple wallets can
recover concurrently. `WalletSession::close()` aborts an active recovery rescan
and waits for it to finish before scheduling `wallet->remove()` and releasing
the `interfaces::Wallet` handle on the wallet strand.

### Wallet History

Each wallet has one `WalletHistory`, which reads all transactions and address
names once and keeps them as plain, immutable records on the GUI thread.
Payment requests, Receive, Addresses and Activity read from it instead of
calling `getWalletTxs()` themselves. A record holds the height of its block
rather than a number of confirmations, so a new block changes no record.
Announced transactions are read again one by one. `changed()` says which
records changed, and work on the wallet strand gets a copy that shares its
data.

### Wallet Coins

Each wallet has one `WalletCoins`, which reads the coins, the locked coins and
the balances in one task on the wallet strand. The balance, Send, the coins
page and Addresses show what it holds and do not read coins themselves. It
reads again when a transaction in `WalletHistory` changes and when a block
matures a mining reward, for which Core announces no transaction. Core doesn't
announce locked coins either, so once a second it compares the list of them,
which is cheap, and reads everything only if that list changed. The amount of
the coins chosen for a payment is added up from the same data.

### Console Scan Aborts and Quit

The in-process console calls Core synchronously, so a scan occupies the console
RPC strand until it returns. While a standalone scan runs, the console accepts
only its matching standalone abort and runs it on the normal node strand:

| Active command | Accepted abort | Target |
| --- | --- | --- |
| `rescanblockchain` | `abortrescan` | The rescan's wallet endpoint |
| `scantxoutset start` | `scantxoutset abort` | Node-wide UTXO scan |
| `scanblocks start` | `scanblocks abort` | Node-wide block filter scan |

Both the standard and parenthesized syntax are accepted. Nested expressions,
`importdescriptors` and `restorewallet` keep the ordinary path. A wallet abort is
declined if the rescan ran without a selected wallet or the selection changed.
The abort rechecks that the scan is still running before it calls Core, its
reply is shown separately from the scan result, and another ordinary command
waits until both calls return.

Standalone `stop` and `stop()` emit `RpcConsoleModel::quitRequested()`, which
requests the same coordinated shutdown as Quit, even while another command runs.
They leave no output or history. Calls with arguments, such as `stop 1000`, and
other spellings keep the ordinary RPC path.

### Debug Log Reads

`DebugLogModel` does not touch Core interfaces. It owns a stateful
`DebugLogReader` (`m_reader`) cursor moved behind a single coalesced `AsyncTask`
(`m_read_task`) on the shared `ThreadPool` with `TaskPolicy::Coalesce`
(no dedicated strand). Rapid refreshes fold into at most one trailing read,
preserving full-reload requests. On shutdown (`DebugLogModel::stop()`), the file
watcher, debounce timer, and `AsyncTask` stop immediately, setting the task's
cooperative cancellation flag checked between chunks.

### Payment URI File Imports

`BitcoinUriFileImport` runs file reads and URI parsing on the shared
`ThreadPool` with `TaskPolicy::CancelPrevious` so slow filesystems do
not block the GUI thread. `ReadPaymentFile()` rejects existing non-regular
files (`!QFileInfo::isFile()`, such as directories, FIFOs, or device nodes)
before opening them. Draft edits, page changes, and teardown discard stale
results, but `ThreadPool::stopAndJoin()` waits for accepted pool tasks to
return, so an OS file read on a regular file that stalls (for example, an
unresponsive network filesystem) can still delay final process exit and keep
the data directory locked until the read finishes.

### Shutdown Sequence

1. `QmlShutdownCoordinator` stops submissions: `QmlInitExecutor` stops its
   shutdown poll timer, models (including `DebugLogModel`) stop their timers,
   watchers, and `AsyncTask`s, and before-interrupt participants
   (`OptionsQmlModel`) flush pending settings and port mapping changes.
2. `QmlInitExecutor::interrupt()` runs `node.startShutdown()` on the pool.
3. After interruption, `WalletManager` closes `NodeSession`'s wallet lifecycle
   domain, disconnects the loader handler off-GUI, drains pending handoffs and
   open `WalletSession`s, and drains wallet preferences.
4. `QmlInitExecutor::shutdown()` calls `NodeSession::close()`, disconnecting
   remaining handlers off-GUI, closing all session-owned strands, and waiting
   for tracked `PreferencesStore` node operations to finish.
5. Only after `NodeSession::closed()`, `QmlInitExecutor` retires the block
   clock subscription and calls `node.appShutdown()` using its direct lifecycle
   handle.

### Temporary Exception: Shutdown Poll Timer

`QmlInitExecutor` polls `m_node.shutdownRequested()` directly on the GUI thread
every 200 ms. At the pinned Bitcoin Core revision (`0956e86333dd4511b29854a9bfa5cb83a84a0700`),
the in-process node backend reads a single atomic flag with no locking or IPC.

This exception keeps shutdown detection responsive even while worker threads are
blocked and avoids an asynchronous poll strand. Recheck this call path on every
Core submodule update: an IPC or potentially blocking backend requires
asynchronous polling with tracked completion. Remove the timer once Core exposes
a shutdown notification callback.
