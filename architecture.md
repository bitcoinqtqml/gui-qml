# Bitcoin Core App architecture and test plan

Contributor guide for the repository root, `architecture.md`. Reviewed 1 January 2027 against [qt6 at 8062dea78f6](https://github.com/bitcoinqtqml/gui-qml/tree/8062dea78f6) with [unmodified Bitcoin Core at 0956e86333dd](https://github.com/bitcoin/bitcoin/tree/0956e86333dd4511b29854a9bfa5cb83a84a0700).

This guide sets project review standards. **Current** describes the reviewed tree. **Required** describes the standard for new or changed code. **Proposed** identifies unsettled work. A passing lint check, open PR or listed upstream idea does not establish that a guarantee exists.

Use this file for design decisions and test ownership. Keep implementation details in [doc/architecture.md](doc/architecture.md), interaction rules in [design.md](design.md), and test inventories in [doc/integration-testing.md](doc/integration-testing.md). Update both architecture documents together when a lifecycle contract changes.

**Start here** · [Ownership](#2-put-state-where-it-belongs) · [Execution and shutdown](#3-execution-lifetime-and-shutdown) · [Settings and scale](#4-settings-startup-and-performance) · [Test setup](#5-test-pyramid-and-framework-setup) · [Acceptance plan](#6-feature-acceptance-plan) · [Open work](#7-remaining-declarative-qml-work) · [Upstream](#8-upstream-backlog-after-the-gui-works-and-merges)

## 1. Compatibility and review contract

**Required:** ship the GUI against Bitcoin Core as it exists today. The `bitcoin/` gitlink in the target checkout defines the build input. A fresh recursive checkout must work with that unmodified tree. No local Core patches, changes under `bitcoin/`, invented wallet interfaces, private test hooks in Core or dependence on an unmerged upstream PR. Keep adapters, tests, mocks and narrowly justified exceptions in this repository. Verify any newer upstream revision separately. Treat an upstream sync as an explicit reviewed change and repeat the compatibility checks below.

At runtime access live Core state through the existing session APIs and public `interfaces::Node`, `interfaces::Chain`, `interfaces::WalletLoader` and `interfaces::Wallet` contracts. The composition root owns the backend lifetime. Models may use a borrowed interface inside the appropriate gateway callback only. Never cache the reference or return a borrowed pointer to QML. Keep backend-specific translation in narrow helpers. Reuse Core types and validation for consensus and wallet rules. Do not duplicate those rules in JavaScript or use RPC to bypass an unavailable interface guarantee.

For every change, a reviewer should be able to answer five questions.

1. Who owns the authoritative state, and what can invalidate it?
2. What does the user authorize, which wallet and network does it affect, and what is actually known after each step?
3. Where does work run, what happens on rejection or cancellation, and who drains it?
4. How does the interface recover from slow, failed or interrupted work without losing edits or repeating an effect?
5. Which smallest deterministic test demonstrates the rule, and what additional boundary needs a real application or process?

Keep commits independently buildable and reviewable. Separate mechanical moves from policy changes, preserve attribution on ports, and attach a regression test to the behavior it protects. Avoid unrelated abstractions or cleanup. Introduce a new owner only for an identifiable lifetime, invariant or independently testable policy. Prefer existing primitives and concrete domain objects. For a new abstraction, explain which requirement the simpler design cannot meet, who owns it, how long it lives, what complexity it removes and how to test it.

## 2. Put state where it belongs

| Owner | Responsibility | Boundary |
| --- | --- | --- |
| Shared data models, when needed | A subset of models providing one owner per scope (such as a wallet or node) for expensive reads, immutable records, indexes and change notifications used by several models | Core decides policy. Consumers own presentation and user intent. Shared data models never depend on the views that consume them |
| Models and domain helpers, `qml/models/` | Wallet and node facts, operations, capability checks, validation, persistence through gateways, typed properties and observable collections | No page names, visual items, popup logic or knowledge of which tab is visible |
| Presentation controllers, `qml/controllers/` | Multi-step routing, competing intents, readiness, interruption, acknowledgment and retry across views | Qt-only, free of Core headers and visual item pointers. Accept typed facts and emit actions. Test without a window |
| Pages, components and controls | Bindings, layout, visual transitions, focus, input and simple local navigation | Forward intent. Do not own backend pending flags, business rules, duplicate collections or ordering protocols |
| Composition and resource owners | Construct dependencies, register types, provide execution domains and enforce teardown | Inject the narrow dependency needed. Keep application-wide lookup out of worker code |

A simple control can call a model directly. Add a controller when a workflow needs coordination. Prefer one controller per independent presentation lifetime. Rebuilding a view must not repeat a command or lose its result. Avoid pass-through controllers, parallel caches and generic job frameworks. A selection that belongs to one window or form must not leak into another through a process-wide singleton.

**Prefer one-way dependencies.** A caller supplies the inputs an operation needs. The operation can return a result or emit a signal without knowing who consumes it. Let the owner of mutable state decide how to apply a late result. For example, the owner of a payment draft can compare it with the submitted draft before clearing the form, preserving any edits made during the send.

**Reference flow (Current).** [PaymentUriHandler](qml/paymenturihandler.h) owns queued requests and in-flight delivery. [PaymentUriController](qml/controllers/paymenturicontroller.cpp) combines window readiness, wallet availability, overlays and Send readiness. [MainWindow](qml/pages/MainWindow.qml) binds those inputs and performs navigation and delivery. Only resolution of the delivered item may advance the queue. An interruption must preserve the request, and an unrelated clipboard action must never acknowledge it. Test the real controller in C++ and exercise the QML wiring with that same type.

### Shared data models

**Required.** Shared data models are a subset of models introduced when independent reads cause demonstrated cost or conflicting answers across consumers. Give each one a concrete domain name, scope it to the resource owner (such as a wallet or node), and inject it into its consumers. A single model can own data that only it uses. No common base class or registry is required.

**Proposed examples.** A peer list and a network summary could share node-scoped peer records while the list owns its filter and selection. For wallets, `WalletHistory` owns transaction records, address labels and lookups by transaction ID and address; `TransactionActivityModel` combines these with payment requests and exposes Qt roles; `WalletCoins` owns outputs, locks and Core-reported balances and may consume history changes to decide when to refresh; `CoinsListModel` owns sorting, filtering and grouping; and the Send draft owns its selected outpoints and maximum recipient.

- **One writer per fact.** Publish related changes together on the GUI thread. Keep indexes and totals reproducible from their inputs. A full read and incremental updates for the same state must agree. For wallets, distinguish Core's trusted balance, the amount available for automatic selection and the sum of explicitly selected outputs.
- **One reason for each copy.** Immutable records may be shared across consumers and worker reads. Explain the lifetime and invalidation of any additional copy. Bound GUI work for a one-record change, including container copies, sorting and notifications.
- **Separate freshness from task execution.** A successful initial load does not imply all later notifications have been applied. Preserve pending IDs and stronger refresh requests across bursts and failures. Use the existing task policies below. `Coalesce` replaces queued work, so the owner must retain any invalidations that must survive replacement.
- **Keep user intent independent.** A refresh must never turn a restricted input selection into permission to spend other coins. Recheck changing facts before applying a delayed result. Core remains authoritative for spendability, preparation and submission.

### State transitions and QML

**Required** for new and changed code:

- Expose typed read-only facts, explicit user commands and a single source for each value. Use a small status enum for mutually exclusive states. Derive `busy`, enabled actions and messages from that state. Distinguish a property change from a repeated event such as a failed attempt.
- Give reusable controls typed inputs and signals for user intent. Bind application preferences such as display unit and amount visibility at the page or component boundary. Keep `Theme` focused on visual policy. A unit selector can request a change without writing global settings.
- For private amounts, require an explicit visibility decision or conceal the value by default. Keep it hidden until the preference is known, including during initialization and teardown. Test both the displayed value and accessible text with the preference missing.
- Set all related fields to a consistent state before emitting signals. Notify only on an effective change. An unchanged refresh must not invalidate a draft. Avoid toggling unrelated properties, assigning over bindings or copying arbitrary maps into a page.
- Bind visual readiness to a presentation controller where necessary. Keep the domain API expressed as intent, such as ensuring a usable address. A model must remain usable in a headless test.
- Guard delegate and child bindings against teardown order (for example, `visible && item ? ... : ""`). `QObject::~QObject()` destroys children in declaration order, and `QQuickItem::~QQuickItem()` reparenting can flip `effectiveVisible` and emit `visibleChanged()` while sibling references are already null.
- Use stable identifiers for selection and incremental Qt model notifications for changing collections. Use direct insert/remove for known changes or [SyncRows](qml/models/listdiff.h) for snapshots. Preserve persistent indexes, unaffected delegates, focus and drafts. Justify resets with a genuine replacement of identity. Test the model with `QAbstractItemModelTester` and view identity in QML.
- Keep `ApplicationModels`, runtime registration, [cmake/qmltypes.h](cmake/qmltypes.h) and test registrations consistent. Prefer required typed properties. Use dynamic values only at a real dynamic boundary, then validate or translate once.

### Editable drafts and transaction review

Editable payment drafts and prepared transactions have independent ownership and lifetimes. Reviewing an externally supplied transaction must preserve existing user edits.

Importing, signing, exporting, cancelling or broadcasting an externally supplied transaction must not mutate an unrelated payment draft. Conversion into an editable draft must be an explicit user operation.

Avoid maintaining synchronized editable and prepared representations of externally supplied transactions. Draft snapshots, restoration mechanisms, revision counters and source-specific cleanup conditions should trigger a review of the underlying ownership boundaries.

Prefer designs that make invalid state combinations impossible and allow model behavior to be verified independently of QML navigation and event-loop timing.

### Code smells in review

**Required** for new and changed code. Treat these patterns as prompts for review. When a change adds a second copy of state or delays an action, identify the owner and the event that makes the action valid. Moving the same synchronization protocol from QML into C++ leaves the ordering problem in place.

- **`Qt.callLater`, zero-interval timers and chained deferrals.** Prefer the event that establishes readiness, such as page activation or creation of the requested delegate. A second timer firing cannot prove that layout has settled. Never use timers, event pumping or queued calls to supply a missing state transition. For unavoidable focus, scrolling or geometry work, name the deferral, scope it to the view, explain the timing dependency and recheck the target when it runs. Test the visible outcome and destruction while pending. Coalescing a burst is fine when evaluation reads current inputs and tolerates repeated, reordered or stale notifications.
- **Snapshot QObjects and mirrored models.** Ask which object can change the value and how long each consumer needs it. Bind to the owner directly. If a detail page must survive a selection change, keep its identity stable for the page lifetime and reuse the underlying data source. Test switching from A to B with a late result for A. Immutable worker results, collection snapshots for `SyncRows` and a fixed record of what the user reviewed are valid reasons to capture values.
- **Scattered `syncX()` calls and refresh counters.** Derive cheap values from authoritative inputs. For cached results, centralize invalidation and emit accurate `NOTIFY` signals. A public `draftRevision` or `detailRevision` read solely to refresh a binding usually hides a missing dependency. Keep request IDs and generations private when needed to reject stale results. Use a signal for a repeatable event.
- **Callbacks that reach back into the caller.** If a helper stores a getter to read its caller's live state, ask whether the caller could supply the value, notify the helper of changes or handle the result itself. When a live query is necessary, keep the callback narrow, make its lifetime explicit and test what happens if the owner shuts down while work is pending.
- **Models tracking each other's update phases.** Keep Qt row notifications for views. If a downstream model needs only the final result of a batch, let the producer signal one completed logical change. Avoid requiring every consumer to track the producer's busy and dirty flags. Keep synchronous lookups correct during row notifications.
- **Edit policy split between a delegate and its model.** Let QML report edits, commit and discard. For a Save action that closes the editor, consider disabling conflicting edits and duplicate submissions until completion. Keep the draft editable after rejection or failure. If editing must continue, let the model decide which completion can clear the draft. Justify any revision counter with the ordering it protects. Test saving B over A, committing A again before B finishes, then delivering the earlier result. After both saves complete, the displayed and persisted values should both be A.
- **Parallel pending flags and repeated cleanup.** Derive `busy` from `AsyncTask::busy()` when one task represents the operation. For a workflow spanning several tasks, identify the owner of the overall phase and derive available actions from it. Keep results and errors in the model. Closing a view cannot undo an accepted write.
- **Manual QObject retirement and release.** Watch for retired-object collections, repeated pointer handoffs and QML destruction handlers that must call a model in a particular order. Prefer Qt parent ownership and component lifetimes. Keep a stable identity while a consumer can still display the object, including during transitions and when hidden. Load expensive data on demand. Justify any additional cache or explicit lifetime protocol with a measured cost or a concrete correctness requirement, and test cleanup when navigation is interrupted.
- **Execution details in domain APIs.** Name helpers for the work they do, such as `SaveSentRecipientLabels`. Expose user intent to QML through commands such as `requestInitialization()`. The page should not need to know whether initialization starts a thread. If switching executors would require renaming a helper or changing its parameters, check whether scheduling belongs at the session or task boundary. Document required ordering or thread affinity at the point of use. Keep execution details in names when callers rely on them, for example when choosing between a blocking call and an asynchronous one.
- **Custom synchronization in feature code.** Apply [ownership before synchronization](#ownership-before-synchronization) before adding a gate or token to coordinate independent lifetimes.
- **Polling for missing notifications.** When a recurring query compensates for a missing wallet or node event, identify the missing guarantee and record an upstream follow-up. Prefer event-driven invalidation and revalidation at the point of use. For necessary polling, document the freshness requirement, bound the work and cadence, avoid overlap, and stop when demand ends.

### User experience is part of the contract

**Required.** Follow [design.md](design.md), the [icon policy](doc/icon-policy.md) and [translator guidance](doc/translator-comments.md). Reuse controls and tokens. Check keyboard-only operation, visible focus and restoration, accessible names/roles, Escape and back behavior, pointer and touch targets, compact and wide layouts, RTL, long translations, text scaling, palette, reduced motion and hidden amounts. The same control should behave consistently across flows.

- Distinguish initial loading, empty, refreshing, stale, unavailable, failure and retry when those states require different user action. Keep usable data visible during refresh. A background operation must remain discoverable after its dialog closes. Surface failures in the originating context.
- Preserve non-secret work on recoverable failure. Protect unsaved edits on close, navigation, wallet change and external input. Closing a popup does not establish that an operation succeeded, stopped or was authorized. Do not reopen a dismissed prompt on an unrelated refresh.
- Treat files, URIs, clipboard text, RPC replies, labels and signer output as untrusted. Bound input while reading, validate against the current network and capabilities, render plain text or deliberately escaped markup, and never fetch resources from untrusted content. Use the existing file-path helpers and `UrlOpener`. Keep local path opening in validated C++ paths, and retain the web scheme allowlist. Test Unicode, spaces, native paths, file URLs, network paths where supported, rejection and partial I/O.
- Use integer satoshis and the project parsers and formatters. Show wallet, recipients, amount, fee, change and consequences before submission. Make full verification values available. Keep editing separate from review. If a relevant input changes, invalidate the reviewed operation and require fresh review. Never silently retarget an action to a newly selected wallet.
- Separate prepared, signed, committed to wallet, accepted by mempool, relay attempted and confirmed. Display only supported facts. An ambiguous result requires reconciliation before retry. Never automatically resubmit a possibly completed payment. Preserve PSBT metadata and privacy. Keep locally recovered parent data out of exports and signer requests unless explicitly required and authorized.
- Minimize secret lifetime. Clear passphrases on success, error, cancellation and teardown. No secrets in persistent settings, console history, diagnostics, fixtures captured from users or CI artifacts. Use synthetic regtest data. Console recall fills the input. Execution requires explicit submission, and a wallet change requires renewed confirmation.

## 3. Execution, lifetime and shutdown

The GUI thread owns Qt models and publishes results. Keep runtime Core calls, blocking I/O, filesystem probes, settings persistence, subprocesses, unbounded computation and large releases off it. A GUI getter must be cheap, deterministic and free of I/O. A method declared asynchronous still needs review of input copying, result application and destruction.

### Ownership before synchronization

**Required.** Treat custom gates, additional cancellation tokens, lifetime flags, pending request registries, condition variables and thread ID checks in feature code as signs that ownership may be split. Before adding one, trace the operation from submission through shutdown.

1. Identify who owes the caller a result, who owns each resource and what keeps it alive until the last use. If the view disappears, who finishes or cancels the work?
2. First try moving responsibility to the resource owner, aligning lifetimes or ordering work on an existing strand. For example, a worker waiting for a Core question needs an answer even if the dialog never opens. Account for the request from the moment the callback accepts it.
3. If synchronization remains necessary, describe the exact ordering that can fail, why simpler ownership cannot prevent it and how shutdown releases every waiter. Add a deterministic regression test that forces that ordering and verifies the outcome without relying on sleeps.

For work whose result belongs to a model, prefer a model-owned [AsyncTask](qml/asynctask.h). Its completion path suppresses delivery after task destruction. Capture worker inputs by value and check the task’s existing cancellation flag at safe points during long reads. If the work must finish after the model disappears, give the session or another longer-lived resource owner responsibility for completion and cleanup.

Keep low-level synchronization inside the session, executor or other resource owner that can enforce the guarantee. Feature models should normally express operations through those APIs and expose their state to QML.

### Choose an execution domain

**Current** execution domains in the reviewed tree. [ThreadPool](qml/threadpool.cpp) is the shared elastic worker pool. A [Strand](qml/strand.h) serializes accepted jobs in FIFO order without dedicating a thread. It provides no ordering against another strand, RPC or wallet user. Pool growth cannot unblock a Core lock, stuck device, filesystem call or dependency cycle. **Required:** bound producers and queued memory, and do not create a thread, strand or shutdown participant for each model.

| Domain | Owner and use |
| --- | --- |
| Lifecycle | [QmlInitExecutor](qml/initexecutor.cpp) serializes initialization, block-clock subscription and final shutdown. Interruption uses the pool so it can run while initialization is blocked |
| Normal node | [NodeSession](qml/nodesession.h) owns node status, peers, bans, normal queries and matching console scan aborts |
| Console | Ordinary synchronous console RPC and command listing have a dedicated serialized domain |
| Wallet lifecycle | NodeSession owns loader subscription, wallet directory access, load/create/restore/migrate serialization. WalletManager reconciles results on the GUI thread |
| Signer discovery | NodeSession isolates enumeration from ordinary queries. Signing stays with the wallet. A second strand cannot bypass Core's wallet lock |
| Per open wallet | [WalletSession](qml/walletsession.h) owns one wallet handle, its serialized work, notifications and retirement. Tracked recovery rescans use `runBackground()` with an abort and drain contract |
| Preferences | [PreferencesStore](qml/models/preferencesstore.h) serializes work for a settings identity. Node-affecting settings use `NodeSession::runOnPreferences` so shutdown accounts for them |
| Independent work | Use the shared executor for isolated jobs with value inputs or exclusively owned worker state. DebugLogReader owns a cursor behind one coalesced read task. Activity CSV export uses a captured snapshot and `QSaveFile` |

### Choose by effect, then by scheduling policy

**Required** scheduling policy for async work:

| Semantics | Mechanism | Required behavior |
| --- | --- | --- |
| One accepted action, such as signing or export | `AsyncTask::run` with `TaskPolicy::RejectIfBusy` | Reject overlap visibly. Accepted work can finish after the UI stops listening. Do not imply rollback |
| Only the newest query matters | `CancelPrevious` | Cooperatively stop obsolete work, suppress its result and retain the latest queued input. Never use this to discard a wallet mutation |
| Notification burst | `Coalesce` | Allow current work to publish and run at most one trailing refresh. Merge invalidations so a full reload cannot be lost |
| Every accepted change matters | `AsyncTask::run` with `TaskPolicy::QueueAll` on a serial `Strand` (or direct `Strand::post` for fire-and-forget prefs) | Let the strand own the FIFO queue. Every accepted write runs to completion even after `cancel()`/`stop()`, while callbacks are suppressed on teardown and rejected submissions do not disturb earlier accepted writes |

For every async operation define admission, inputs, effects, completion, invalidation and teardown. Capture values and the relevant resource identity. On delivery check lifetime **and** relevance. A live receiver can refer to a different wallet, address or transaction. Distinguish failure from a superseded result. Capture transient notification facts when Core emits them.

- **Check admission.** `AsyncTask::run()`, `NodeSession::run()` and `WalletSession::run()` return `false` on immediate rejection. No completion callback follows for that attempt. Resolve only that attempt's pending state, exactly once, and report actionable errors. If a second click is rejected while signing, the first signature request still owns its result. Explain any deliberately ignored best-effort submission.
- **Handle delayed failure.** An accepted follow-up can fail to launch when its executor closes. `on_failed` is optional in the API. Supply it whenever the operation owns pending state or needs a terminal outcome so both launch failure and worker exceptions reach the owner. Explain why a best-effort task can safely omit it. A `true` return does not guarantee a result for every input under replacement or cancellation.

**Proposed.** Mark these submission methods `[[nodiscard]]` so the compiler can flag unchecked calls.

[AsyncTask](qml/asynctask.h) is controlled on the GUI thread. `cancel()` allows reuse and `stop()` ends admission. Neither waits for a worker. Cooperative cancellation requires checkpoints, and blocking calls may return later. `RejectIfBusy` and `QueueAll` preserve accepted work while suppressing GUI callbacks and destroying discarded results off-GUI. `QueueAll` requires a serial executor (`Strand`) so FIFO execution and completion order match submission order. Use session closure and explicit drain callbacks for resource safety. [DropOffGui](qml/executor.h) is best effort and can destroy inline after rejection. It cannot guarantee thread-affine teardown.

Treat cancellation, backend interruption and resource release separately. If an abort must unblock a running job, it needs a path that can run while that job is blocked. Release the target only after both calls finish. Use the drain callback to confirm resource release.

### Session and wallet ownership

Session QObjects live on the GUI thread. Worker state can outlive a view. Capture session-owned shared state or value inputs, never an owning reference that can destroy a GUI QObject on a worker. An atomic or guarded pointer does not extend the receiver's lifetime. If the receiver can disappear before posting, use `guithread::PostToGui()` with shared state and resolve the receiver on the GUI thread. Keep mutable model fields and callback lists on that thread.

A drain callback may execute on the underlying executor or inline during shutdown. Marshal GUI changes explicitly. Never hold app locks while disconnecting Core handlers, invoking external callbacks or emitting signals that may reenter the owner.

[WalletManager](qml/walletmanager.cpp) owns membership, selection, display names, pending handoffs and retirement. `OpenWalletsModel` provides incremental rows for live views. `openWallets` is a compatibility projection. `WalletListModel` includes discoverable closed wallets. `WalletPreferences` owns wallet-scoped preferences independently of WalletSession.

1. Subscribe before enumeration. Reconcile loader callbacks, initial handles and command results by wallet identity. A notification alone does not prove completion of an import or successful membership.
2. Install unload observation promptly. Keep loader callbacks short under Core locks. Prepare pending state on the wallet's own strand. A migration rollback can wait for release of the last handle. Never queue that release behind the migration itself.
3. Before adoption recheck setup success, unload and closing state. Retire duplicates, failed imports and unadopted handles off-GUI. Account for pending GUI handoffs until adopted or drained. Preserve the current selection on unrelated external loads.
4. Fence new actions on observed unload. Select a valid fallback before removing the selected row. Keep retiring objects private until drained. Tie completion to the correct wallet instance even if its name is reused. Abort and await active recovery rescans before removal and handle destruction.

### Shutdown and failure

Follow [shutdowncoordinator.cpp](qml/shutdowncoordinator.cpp) and [bitcoin.cpp](qml/bitcoin.cpp). Each phase completes through an explicit acknowledgment. Repeated quit is harmless.

1. Close admission, stop polling, timers and watchers, resolve outstanding interactive Core questions and stop producers. Before-interrupt participants finish accepted settings and port-mapping work.
2. Interrupt via `node.startShutdown()` on the pool. A blocked ordinary RPC must not prevent initiation of shutdown.
3. When wallets are enabled, close the wallet lifecycle domain, disconnect the loader off-GUI and drain early and late handoffs, pending sessions, open and retiring wallets, background recovery and wallet preference work.
4. Close remaining NodeSession domains and handlers. Wait for tracked settings calls. Only after session closure may the lifecycle owner retire its subscription and call `appShutdown()` on the normal path.
5. Keep Core objects and executors alive until dependent work and destruction finish. Final pool joining belongs to application teardown outside interactive event handling. A fatal exception follows the separate fatal reporting and failure-exit path. Do not assume ordinary shutdown or destructors ran.

Standalone console `stop` and `stop()` request coordinated quit without history or output. Calls with arguments follow normal RPC handling. The normal node domain may run the matching standalone abort for an active console scan. Pair `rescanblockchain` with `abortrescan`, `scantxoutset start` with `scantxoutset abort`, and `scanblocks start` with `scanblocks abort`. Recheck liveness and the original wallet endpoint. Refuse ambiguous targets. Account for both completions. Do not generalize this into unrestricted priority RPC execution.

## 4. Settings, startup and performance

### Settings have different authorities

| Scope | Current responsibility | Required invariant |
| --- | --- | --- |
| Appearance across networks | [GlobalPreferences](qml/models/globalpreferences.h) and [PreferencesStore](qml/models/preferencesstore.h). Normal startup reads initial values synchronously before main QML engine startup and queues missing-key migration on the global strand; early startup error dialogs in [bitcoin.cpp](qml/bitcoin.cpp) still construct a default-initialized `GlobalPreferences` and do not yet apply saved appearance preferences | Preserve palette, scale and motion across networks from the first frame (including early startup dialogs once wired). Migrate only missing keys. Never promote a wallet preference to global scope |
| Network and display | [NetworkPreferences](qml/models/networkpreferences.h) through PreferencesStore | Preserve network identity, language fallback, display unit, privacy and existing keys. Do not silently change a user's network defaults |
| Wallet | `WalletPreferences` | Use stable wallet identity including the unnamed wallet and network scope. Reject late replies for a retired or reopened instance |
| Runtime node | `RuntimeNodeSettings`, `CoreSettingsModel` and `OptionsQmlModel` | Respect Core precedence. Distinguish effective startup value, user draft, accepted write, verified readback and restart needed |

**Current:** `OptionsQmlModel` derives restart requirements directly from current versus startup values and combines each Core settings save and readback into one ordered unit on the preferences strand via `NodeSession::runOnPreferences` with `TaskPolicy::QueueAll` (using a separate `QueueAll` task for display preferences). **Required:** account for every write and apply UI reconciliation only when no newer write in that task remains in flight. A single FIFO job does not create a transaction across Core and QSettings. Test partial failure, submission rejection, failed readback and close between steps. Never clear a newer edit or hide a persistence failure behind a stale success.

**Required:** onboarding discovers existing directories, configuration and settings without committing a proposed change. Show what is inherited or overridden. Check the chosen directory on selection and revalidate at final apply. Cancel must preserve existing data. Preserve backup and recovery behavior when settings are unreadable. Apply once after consent. Model readiness, error, retry and quit explicitly. A directory probe does not reserve a future lock.

### Existing exceptions and the rule for new work

**Required:** [Interface lint](ci/lint/check_core_interface_access.py) checks source patterns and allowlists. It cannot prove thread affinity, safe lock ordering or lifetime. A file on the allowlist has no general permission to bypass a gateway. Document any exception at the call site with scope, rationale, failure behavior, test and removal trigger.

**Current exceptions:**

- `QmlInitExecutor` polls `shutdownRequested()` every 200 ms on the GUI thread for the pinned in-process atomic implementation. Recheck the call chain at each Core sync. Require tracked async access for any blocking or IPC implementation. Do not copy this exception.
- [Onboarding](qml/onboarding_settings.cpp) probes an inactive wallet directory through read-only `wallet::ListDatabases`. Keep this narrow until a path-scoped public interface exists. Never switch global arguments just to inspect another path.
- [NodeModel::showRuntimeQuestion()](qml/models/nodemodel.cpp) runs a local `QEventLoop` when a synchronous Core `ThreadSafeQuestion` arrives on the GUI thread, waiting until the queued runtime dialog resolves or shutdown cancels it (worker-thread callers block on a `std::future`). Keep this narrow to the existing synchronous Core callback contract; do not introduce new nested loops for app-owned dialogs.
- [Bootstrap](qml/bitcoin.cpp) and [startupdialog.h](qml/startupdialog.h) perform early settings and language work and contain local event loops for existing startup, dialog, preparation and early shutdown paths. These are migration constraints. Do not introduce nested loops, `processEvents()` waits or new blocking cross-thread calls to make asynchronous initialization look synchronous. Prefer a ready signal plus readable state, continuation and explicit quit handling before showing the first dependent view.

### Qt and scale

**Current:** Qt 6.2 is the compatibility floor. The matrix builds and tests Qt 6.2, 6.4 and 6.10. **Required:** run strict [QML static analysis](doc/qml-lint.md) on Qt 6.10+, keep explicit `PropertyChanges` targets, avoid casts to inline component types on older Qt, and avoid `pragma ComponentBehavior: Bound` while 6.2 is supported.

[Application QML packaging](cmake/BitcoinQml.cmake) already uses `qt6_add_qml_module()` for the application and test executables. Resource collections also remain in use. Keep resource aliases and compatibility variants aligned. Static typing improves compiler coverage without guaranteeing native compilation of every expression. Apply [cache policy](qml/qmlcachepolicy.cpp) before application or engine creation. Qt 6.6+ selects embedded AOT units, and older versions disable disk cache. Test against stale host caches.

For history, peers, logs and console output, virtualize visible rows, cap previews, reset pooled delegates and preserve keyboard position across diffs. Keep expensive delegates lazy. Bound reads and temporary allocations as well as the final result. [Activity export](qml/models/activityfilterproxymodel.cpp) still snapshots visible model data on the GUI side before worker formatting and writing. Measure that step separately. Never read a live proxy on a worker. Preserve CSV quoting and formula guards.

For performance-sensitive changes include a repeatable workload, Qt version, renderer, build mode, hardware and before/after measurements. Exercise an empty wallet and a large history such as 20,000 transactions, sustained notifications, a long console reply and a blocked worker as relevant. Record time to first usable state, input or frame stalls, peak memory, queued work and close time. Compare like for like. A smooth average can hide a long blocking frame.

## 5. Test pyramid and framework setup

Every bug fix should identify the invariant that failed and the lowest layer that can reproduce it. Put most cases at the lowest deterministic layer. Add fewer tests as dependencies increase. A new high-level scenario must identify a failure invisible to a cheaper test. Avoid quotas and repeated copies of the same matrix. Static analysis, sanitizers, accessibility reviews and performance measurements complement every layer.

| Layer, broadest first | Harness and real boundary | What to prove |
| --- | --- | --- |
| 1. Domain, controller and concurrency | [CTest registration](test/CMakeLists.txt), Qt Test, `bitcoinqml_unit_tests`, `bitcoinqml_bootstrap_tests`, test helpers under `test/mocks/` | Pure transforms, state tables, invalid inputs, signals, model diffs, settings scope, stale replies, cancellation, conflict and shutdown. No running node required. Use real threads only when concurrency is the claim |
| 2. Component and view | `bitcoinqml_qmltests`, Qt Quick Test, [engine setup](test/qml/qml_tests_main.cpp), real controls and Core-free controllers with narrow fakes | Bindings, one intent per action, error presentation, keyboard, accessibility, responsive layout, focus and destruction. Exercise a few representative states rather than reimplementing a controller in a mock |
| 3. In-process integration | [bitcoinqml_integration_tests](test/integration/CMakeLists.txt), production application and a real regtest node per test function or data row | Actual QML → model → session → Core behavior and notifications. Arrange or verify through RPC. Exercise the user action through the UI. No automation bridge needed |
| 4. Process and compatibility | [Python functional workflow](.github/workflows/gui-functional-tests.yml), isolated processes, local test bridge and selected real binaries | CLI, startup, restart and persistence, process signals, native or external boundaries, multi-node behavior, migrations, existing-instance handoff, external signers and exit status |

**Test the contract.** With `ManualExecutor`, reject a second action while the first is pending, then finish the first and verify one result. Separately close the executor before a coalesced follow-up launches. Verify one failure and no stuck busy state. In QML, assert visible behavior and public signals. Avoid depending on delegate parent chains, incidental row positions or the exact HTML Qt generates.

**Example test plan for payment files.** Cover parsers, size limits, error mapping, superseded reads and submission rejection with unit cases. Use a focused QML test for disabled review and draft preservation while pending. Use one real drop with an actual file for integration. Add a process case only for command-line delivery or another distinct process boundary. Keep adverse-order cases in the deterministic suite.

### Register a test where it belongs

**C++.** Follow a neighboring `test/test_*.cpp` suite and register it in the target and Qt Test registry. The [unit runner](test/test_unit_tests_main.cpp) selects regtest and an isolated datadir. Keep settings and fixtures isolated too. Use data rows for transitions. Verify signal counts, observable values and absence of unintended effects. Use `QSignalSpy` before the action. Replaying a change notification is different from replaying an action.

**QML.** Add `tst_feature.qml` to [bitcoin_qmltests.qrc](test/qml/bitcoin_qmltests.qrc). CMake creates one `bitcoinqml_qmltests_feature` CTest process per listed suite. Every QML suite has a timeout of 300 seconds. The combined executable is useful for cross-engine diagnosis but bypasses CTest output checks. Qt 6.3+ fails unexpected warnings and critical messages, including setup and teardown. On 6.2 suites run with that enforcement disabled. [bitcoinqml_qmlwarning_tests](test/qml/test_warnings.py) is a separate harness self-test with deliberate probes. Never count it as feature coverage.

**Integration.** Register the module source and case in the [runner](test/integration/runner/test_cases.cpp), keep shared helpers in the integration fixture and assign the latest stage needed. CTest names use `bitcoinqml_integration_<group>` with labels `integration` and the group. Stages 1–3 exercise both wallet modes except the foundation fixture self-test. Stages 4–9 use wallets. Stages are ownership boundaries, not evidence of independently buildable intermediate ports.

| Stage | Group | Primary responsibility |
| --- | --- | --- |
| 1 | `foundation` | Lifecycle, shutdown, fixture behavior |
| 2 | `node_setup` | Shell, navigation, settings, block clock |
| 3 | `node_tools` | Console, peers, debug log, node tools |
| 4 | `wallet_management` | Open, select, close, import, backup, migration |
| 5 | `wallet_activity` | History, receive, requests and paid-state changes |
| 6 | `wallet_sending` | Draft, fee, selection, review and submission |
| 7 | `psbt` | PSBT handling and replacement |
| 8 | `signers` | Watch-only and external signer flows |
| 9 | `payment_import` | URI import, paste, drag and drop, conflicts and review |

**Functional.** Add a named scenario with stage metadata to the closest `interface_qml_*.py` suite. Keep one isolated profile per scenario. The 11 feature suites and decimal-comma check are separate from integration CTest. Select exact stages or named cases. Use [QmlDriver and the test bridge](doc/test-bridge.md) only where a process boundary requires it. Prefer stable `objectName`s and natural input. Keep automation-only behavior out of production builds. Compile automation only in dedicated builds and activate it explicitly with a private local socket. Keep it out of releases. Do not add or modify Bitcoin Core tests.

### Run locally

From a clean project root with [build dependencies](README.md) available, including the Qt private headers needed by older distributions, start with a normal non-automation build. These are POSIX examples. Use a suitable display or the CI platform wrapper for the host.

```sh
git submodule update --init --recursive
git submodule status -- bitcoin
git -C bitcoin status --porcelain
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DBUILD_APP_TESTS=ON -DENABLE_TEST_AUTOMATION=OFF -DENABLE_IPC=OFF
cmake --build build --parallel 2
ctest --test-dir build -N
ctest --test-dir build -L '^unit$' --output-on-failure
ctest --test-dir build -L '^qml$' -j 2 --output-on-failure
ctest --test-dir build -L '^integration$' --output-on-failure
```

Check the submodule status for the expected gitlink with no divergence and the second status for no local modifications. Check discovery before accepting a filtered run. Focus a C++ class, a flaky QML suite or an integration stage as follows.

```sh
BITCOIN_QML_TEST_CLASSES=PaymentUriControllerTests \
  ctest --test-dir build -R '^bitcoinqml_unit_tests$' --output-on-failure
ctest --test-dir build -R '^bitcoinqml_qmltests_mainrouting$' \
  --repeat until-fail:20 --output-on-failure
ctest --test-dir build -L '^wallet_activity$' --output-on-failure
ctest --test-dir build --output-on-failure
```

The unfiltered run also catches checks outside the selected labels. Some startup and datadir checks require UNIX, app tests and automation together. Use a separate build for process tests. Set the binary explicitly to avoid accidentally exercising the non-automation build.

```sh
cmake -S . -B build-functional -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DENABLE_TEST_AUTOMATION=ON -DBUILD_DAEMON=ON -DBUILD_APP_TESTS=OFF -DENABLE_IPC=OFF
cmake --build build-functional --parallel 2
export BITCOIN_CORE_APP="$PWD/build-functional/bin/bitcoin-core-app"
export QT_QUICK_BACKEND=software
python3 test/functional/interface_qml_startup.py --list
python3 test/functional/interface_qml_startup.py --case bridge-protocol
python3 test/functional/interface_qml_shutdown.py --case 'onboarding-*'
```

For the full matrix reproduce the workflow's binary locations, compatible release fixtures, daemon and display setup. An isolated bridge smoke test covers none of those additional boundaries. Use a separate Qt 6.10+ configure with `-DENABLE_QML_LINT=ON` and build target `qml_lint`. Run [app and Core lint, clang-tidy and sanitizers](doc/ci-checks.md) with the pinned toolchain. The sanitizer job uses Core's generated `with_sanitizer_env.py` wrapper, CTest and the onboarding and wallet-loading shutdown cases. Do not substitute an assumed `interface_gui.py` target. See [sanitizers.md](doc/sanitizers.md) for the exact LSan setup and negative controls.

### Determinism and failure diagnosis

1. Use [ManualExecutor](test/mocks/manualexecutor.h) to separate submission, worker execution, queued GUI delivery and follow-up work. `step()` runs one job. `drain()` empties the manual executor only. Test cancellation or wallet change between work and delivery. Neither manual execution nor an empty queue proves thread affinity, timer completion or resource drain.
2. Use real threads for lock contention, actual affinity, responsiveness, abort and concurrent teardown. Gate an exact operation and install unconditional release via a scope guard before any failing assertion. Never block a GUI thread that must deliver the condition. Use bounded `QTRY_*` with observable predicates. Drain and check success before changing mock functions or reading worker counters. Async barriers must outlive timeout paths.
3. Register types once and create engine-owned fixtures per engine. Keep QObject ownership unambiguous. Never share stale engine-specific objects. Restore theme, focus, scroll, popups, locale, environment and mutable controls even on failure. Share expensive immutable setup only after each test passes alone and in the suite. Probe accessibility support before shared controls where activation mutates roles. Keep the Qt 6.8+ test GC workaround scoped to its test environment.
4. Wait for observable delegate existence, sizing, focus or operation completion. Flush explicit deferred destruction only where needed. Avoid arbitrary waits, log-line timing windows and optimistic retries. Test fatal exceptions and interrupted work in controlled C++ cases. Reserve process tests for actual exit, signal and startup boundaries.
5. Preserve failing seed or data row, exact build, logs, renderer, test order and symbolized all-thread stack traces. Compare the base and PR under the same conditions. A cancelled job is unverified. A shared failure merits investigation even if unrelated to a PR. Never hide a defect by widening a suppression, extending a timeout or deleting an assertion without equivalent coverage.

## 6. Feature acceptance plan

**Required** minimum risk analysis for future work. Choose the relevant rows and add cases where behavior changes. The examples are test obligations, not claims that every case already passes.

| Change | Broad deterministic coverage | Focused UI or boundary evidence |
| --- | --- | --- |
| Shared data models | General lifecycle: use `ManualExecutor` to deliver changes during initial load, refresh, failure, retry and owner close; verify incremental updates agree with a fresh read and idle work stays bounded. Wallet-specific: compare incremental results after replacement, reorg, maturity and lock changes | General: verify views preserve filters, selection and drafts across refreshes. Wallet-specific: exercise a payment arriving during address restoration and loss of the last selected input during Send Max, verify the displayed address and actual prepared inputs, and measure large histories with many unsettled transactions as well as confirmed ones |
| Receive and repeat | Delay preferences, deduplicate equivalent ensures, preserve explicit next and type choice, validate payment against the original address, retry unlock, cancel, unload | Repeat from Receive and Activity, preserve metadata and type, allocate one fresh address, prevent a later close from clearing the draft |
| Open wallets and recovery | Notification before enumeration, duplicate handle, failed adoption, migration rollback, external unload, close and reopen with the same name, delayed rescan abort | Unaffected views retain identity and drafts. Check selected-wallet fallback and shutdown with an active recovery |
| Activity, selection and files | A → B → clear with a late A result, filtered selection at unchanged count, same-ID replacement, missing data, stale import, size limit and rejected export | No wrong transaction during transitions. Check actual paste/drop, preserved scroll, file contents, display units and failure without partial replacement |
| Send, PSBT and RPC | Fee and amount boundaries, edited inputs after review, locked/watch-only/external signer cases, missing prevouts, repeated submit, ambiguous commit, recalled command switching A → B → C | Confirm the wallet and reviewed bytes, no extra metadata in exports, no accidental execution, correct post-commit status. Verify representative outcomes against regtest |
| Settings and startup | Both readiness orders, already-ready values, precedence, permission loss, partial write, superseded readback, repeat finish, shutdown during save | Restart verifies scope, first frame, preserved config and cancelled onboarding. Empty directory prompts once. A queued URI waits through modal dismissal |
| Shell and accessibility | Filter removes the selected peer, disconnect, compact fallback, dialog cancel, error and retry | One reachable tab stop per segmented control where intended, arrow navigation, screen-reader role/name, focus after close, scale and translated layouts |
| Lifecycle and performance | Reject after close, no GUI delivery after destruction, accepted commands drain, subscriptions retired once, controlled blocked workers | Real quit during loading, slow RPC, signer or rescan. Verify responsiveness, exit and datadir release. Record behavior of dependencies that cannot be interrupted |

### Before merge

- Check [code smells in review](#code-smells-in-review) when changing state ownership, scheduling or QML bindings. Explain any timing dependency or duplicate state that remains.
- Declare ownership, trust boundaries, risks and acceptance criteria in the PR. Name the existing primitive reused or explain the missing invariant. Split unrelated concerns. Include reproduction instructions and evidence that a regression case fails before the fix when practical.
- Run affected classes and components first, then relevant integration stages and process scenarios. Record exact commit, Core gitlink, build options, platform, Qt version and results. Confirm test discovery, wallet modes and stage selection. A skipped test or unbuilt target is not a pass.
- Review the CI matrix, dependency builds and packaged artifacts separately. Include a supported macOS run for focus, shortcuts, paths and native dialogs. Exercise IPC-enabled and disabled configurations where relevant. Run sanitizer and lint jobs on the final integrated revision. Triage failures and document any explicit residual risk. Do not infer correctness from mergeability.
- For UI changes provide reproducible states and screenshots where useful. Include error, empty, busy, cancellation and recovery paths. Verify keyboard and accessibility behavior in addition to pixels. Keep evidence free of personal data.
- For each new dependency exception record the smallest reproducer, affected versions, precise scope, negative control and removal trigger. Review the exception at dependency upgrades. Keep the stock Core tree clean after verification.

### Core sync checklist

1. Record the previous and proposed gitlinks and inspect the upstream range for changed interfaces, callback locks, wallet ownership, shutdown and argument semantics. Revalidate every documented exception against the new source.
2. Build from clean submodules with matching upstream tools and unmodified headers. Check application compilation, mocks, lint, Qt compatibility, IPC variants and normal and wallet-disabled startup. Exercise existing wallet and settings data only through disposable fixtures.
3. Run affected model and integration matrices, process compatibility cases and sanitizer checks. Report remaining limits before adopting the pin. Keep unrelated feature changes out of the sync. If the contract is insufficient, retain the safe behavior or defer the capability.

## 7. Remaining declarative QML work

**Proposed** remaining post-batch declarative QML follow-ups (items already implemented in `PaymentRequestModal`, `ReceivePage`, and `OpenWalletsModel`/`WalletManager` have been retired).

| Area | Next small change |
| --- | --- |
| Peers | Reconcile selection by node ID after membership changes and keep compact navigation and focus in the split view |
| Activity | Continue consolidating detail identity reconciliation in `TransactionActivityModel` so replacement and back navigation keep distinct intents without arbitrary property copying |
| Onboarding | Verify `PostOnboardingWalletRouteController` handles inputs ready before construction, keeps payment delivery blocked through creation handoff, and never restarts onboarding when closing the final wallet |

## 8. Upstream backlog after the GUI works and merges

**Proposed** candidate upstream work. First land a functioning, tested app on unmodified Core. For any unmet guarantee, tell the user what can be verified and fail safely where necessary. After merge, reproduce each candidate on then-current upstream, open a focused issue or PR with compatibility and test rationale, and wait for adoption. Retire a workaround only after a reviewed pin update, passing regression coverage and removal of the corresponding exception.

| Topic | Current limit and app responsibility | Candidate upstream change |
| --- | --- | --- |
| Shutdown notification | The in-process poll is a narrow temporary exception. Account for shutdown requested before subscription | Level-aware notification for internal, RPC and OS-triggered shutdown, dispatched outside the signal handler |
| Wallet loader callbacks | Early wallet callbacks can precede committed membership. Reconcile snapshots, late callbacks and retirement without blocking under loader locks | Document callback locks, ordering and disconnect completion. Offer committed-membership observation |
| Empty legacy migration | Migration can have no primary wallet. Distinguish this case from an ordinary loaded wallet and handle missing results safely | Explicit migration outcome for an empty legacy wallet |
| Scoped wallet unlock | Local temporary unlock guards cannot preserve a newer concurrent RPC deadline with unconditional lock. Relock only when this operation actually unlocked | Scoped authorization or conditional release respecting RPC deadlines, explicit locks and passphrase changes |
| Concurrent metadata writes | Serialized local metadata edits cannot prevent a simultaneous RPC label update. Preserve drafts and surface detected conflicts | Conditional writes with an expected base and explicit conflict, missing and error results |
| Wallet close boundary | Local unload observation cannot establish the backend's exact close boundary | Shared close/admission rule for protected mutations and draining admitted effects |
| Transaction commit outcome | Commit returns void. Subsequent wallet and mempool observations lack causal rejection details. Avoid blind retry | Structured commit and submission outcomes plus scoped input preconditions, with no promise of atomic network propagation |
| External signer I/O & cancellation | Hardware operations may hold wallet locks across device I/O. A stuck child can outlive UI cancellation | Capture immutable signer inputs under lock, run device I/O outside it and revalidate. Add bounded cancellation and cleanup for signer subprocesses |
| Fee and sweep preview | App fee and sweep previews can become stale. Revalidate before commitment | Read-only preparation result for fees, sweep and insufficient funds using Core rules |
| Multi-key signing capabilities | Avoid inferring unsupported signing capabilities from a coarse wallet category | Typed multi-key capability queries if a concrete UX needs them |
| Wallet state notifications | Mempool exits, external coin locks and wallet tip advances can change GUI state without a wallet transaction update. Even with no watched transactions, the history timer probes transaction status to learn the wallet's last processed block because a block without wallet transactions can advance confirmations or mature a reward; transaction notifications alone will not replace both timer duties. Bound fallback checks and revalidate before use | Expose scoped notifications for affected transaction IDs, locked or unlocked outpoints, and the wallet's last processed block (initial wallet tip hash and height plus updates after connects and disconnects, covering same-height reorgs and wallet lag behind the node), with documented ordering and teardown |
| Incremental history reads | Full history reads and incomplete replacement hints increase refresh cost. Bound presentation work and reconcile affected rows | Consistent paged or incremental reads with cancellation and explicit replacement identity |
| Path-scoped wallet discovery | The proposed datadir cannot be inspected through a loader tied to the active configuration | Read-only directory inspection with explicit path and network |
| Chain-attachment locking | Catch-up scans may delay validation callbacks and other wallets. An extra GUI worker cannot resolve shared lock contention | Narrow locking during chain attachment with upstream ordering and recovery tests |
| Backup & export destinations | A path check cannot exclude every externally open wallet database or a concurrent replacement. Refuse unsafe destinations | Lock-aware backup and watch-only export destination checks or protected replacement |
| Mixed-input PSBT prevouts | Missing parent data on finalized inputs can impede mixed-input signing. Validate wallet-known parents and contain temporary data | Recover known prevouts for local signing while preserving export and external-signer privacy |
| Fee-bump eligibility notifications | Unrelated recipient spends of an unconfirmed output can change `transactionCanBeBumped(parent)` without guaranteeing a wallet notification for the parent. Recheck eligibility on open/reactivation and relevant wallet updates, and revalidate at Speed Up preparation and commit | On mempool child admission/removal (including replacements and blocks), notify wallet observers with deduplicated affected parent txids (or a narrow capability invalidation callback) |
| Wallet rescan cancellation | Aborting a background rescan captures a wallet pointer whose lifetime is tied to the rescan frame; detaching must wait for any in-flight abort outside the control mutex | A wallet rescan operation with a lifetime-safe cancellation handle and explicit completion notification |
| Wallet migration error outcomes | `migrateWallet` returns translated/original text without a typed error code for incorrect passphrase vs I/O or corruption; callers must not rely on translated string matching | Structured migration failure enum distinguishing passphrase-required/incorrect-passphrase from fatal I/O and format errors |

For Core review start with the pinned [wallet interface](https://github.com/bitcoin/bitcoin/blob/0956e86333dd4511b29854a9bfa5cb83a84a0700/src/interfaces/wallet.h), [node interface](https://github.com/bitcoin/bitcoin/blob/0956e86333dd4511b29854a9bfa5cb83a84a0700/src/interfaces/node.h) and [wallet implementation](https://github.com/bitcoin/bitcoin/blob/0956e86333dd4511b29854a9bfa5cb83a84a0700/src/wallet/wallet.cpp). Recheck implementation-specific hypotheses before filing them.

**Qt follow-ups (Proposed).** Keep the native file-dialog race report as a reproduction task on stock Qt and avoid blanket TSan exclusions. Keep the narrow Qt hash-mixing exception and Qt software texture-cache suppression under the documented negative controls. Re-test the minimum-version workarounds, GC setting, accessibility probe and warning gate on each Qt update. Remove a workaround only when the affected supported configurations pass without it. **Current:** AOT packaging is already implemented; future work should measure compilation coverage and startup behavior.
