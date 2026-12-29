# Bitcoin Core App architecture

How the Bitcoin Core App separates models, presentation workflows, views and
background work. Read this before adding or refactoring C++ models, UI
controllers, asynchronous tasks or QML wiring. It states principles, ownership
boundaries and review standards; exact implementations live in code.

## Sources of truth

- [design.md](design.md) owns visual design, shared controls, layout,
  accessibility, keyboard behavior and Qt 6.2 QML constraints.
- [doc/qml-lint.md](doc/qml-lint.md) owns `qmllint` static analysis,
  [cmake/qmltypes.h](cmake/qmltypes.h),
  [ApplicationModels](qml/applicationmodels.h) and Qt 6.2 compatibility rules.
- [doc/ci-checks.md](doc/ci-checks.md) owns repository lint, clang-tidy and
  sanitizer CI entry points.
- [doc/integration-testing.md](doc/integration-testing.md) owns integration
  test stage boundaries and the split between integration and functional tests.
- [doc/sanitizers.md](doc/sanitizers.md) owns sanitizer build configurations and
  narrowly scoped Qt dependency exceptions.
- [check_core_interface_access.py](ci/lint/check_core_interface_access.py)
  statically enforces sole-owner gateways for Bitcoin Core interfaces and
  `QSettings`.
- [executor.h](qml/executor.h) defines the off-GUI execution boundary
  (`execution::Executor`, `execution::DropOffGui`), paired with
  [threadpool.h](qml/threadpool.h), [strand.h](qml/strand.h),
  [asynctask.h](qml/asynctask.h), [guithread.h](qml/guithread.h) and
  [listdiff.h](qml/models/listdiff.h).
- [nodesession.h](qml/nodesession.h), [walletsession.h](qml/walletsession.h)
  and [preferencesstore.h](qml/models/preferencesstore.h) own all access to
  `interfaces::Node`, `interfaces::Wallet` and persistent `QSettings`.

This file owns architectural judgment: where state lives, which layer owns a
workflow, how work crosses threads and which patterns to reject in review.
Existing code is evidence of current behavior, not architectural authority.
When older code disagrees with this file, follow this file for new work and do
not expand legacy patterns.

## Principles

- **One authoritative owner per piece of state.** Never mirror or duplicate
  domain state in QML or across layers.
- **Declarative views, imperative C++ state machines.** QML describes what the
  interface looks like for the current state and forwards user intent; C++ owns
  domain state transitions, off-GUI work and conditional workflows.
- **Keep the GUI thread non-blocking.** All Bitcoin Core interface calls,
  persistent `QSettings` access, disk I/O and worker thread joins stay off the
  Qt GUI thread.
- **Preserve static types.** Typed C++ interfaces and QML bindings let
  `qmllint` catch errors at build time and allow ahead-of-time QML compilation
  without runtime fallback.
- **Test each layer at the cheapest deterministic boundary.** Cover domain and
  state-machine logic in window-free C++ unit tests, view wiring in focused QML
  tests, and real-node or process behavior in integration and functional
  suites.

## Three-layer responsibility model

| Layer | Directory | Responsibility |
| --- | --- | --- |
| **Models** | [qml/models](qml/models) | Application data, domain and business operations, `QAbstractListModel`s and off-GUI async work through sole-owner gateways. Strictly independent of view and presentation state. |
| **Controllers** | [qml/controllers](qml/controllers) | Qt-only (Bitcoin Core–free) presentation state, navigation policy, interaction sequencing, interruption and retry rules, and cross-page workflow coordination (for example, [PaymentUriController](qml/controllers/paymenturicontroller.h)). |
| **Views and controls** | [qml/pages](qml/pages), [qml/components](qml/components), [qml/controls](qml/controls) | Declarative property bindings, layout, focus, design-system tokens, visual transitions and forwarding user intent. |

Boundary rules:

- **Models never depend on view state.** A model in `qml/models/` does not know
  about item visibility, active tabs or pages, popups, animations or window
  chrome, and does not depend on `QtQuick` visual items.
- **UI controllers are Qt-only and view-agnostic.** A controller under
  [qml/controllers](qml/controllers) never includes Bitcoin Core headers
  (`<interfaces/node.h>`, `<interfaces/wallet.h>`, and so on) and never holds
  pointers to QML views. It accepts typed inputs through `Q_PROPERTY` bindings,
  evaluates presentation policy and state transitions in C++, and emits intent
  or action signals.
- **Views supply typed inputs and carry out visual actions.** QML binds view
  readiness and visibility into controllers, responds to controller signals by
  opening a page or dialog, and forwards user actions back to models or
  controllers. See [design.md](design.md#file-structure) for the split between
  `controls`, `components` and `pages`.

### Reference controller pattern

When a feature has both domain ownership and cross-page presentation rules,
keep domain state in a model/handler and place presentation coordination in a
dedicated Core-free controller under [qml/controllers](qml/controllers).

For example, [PaymentUriHandler](qml/paymenturihandler.h) owns the payment-URI
queue and delivery-in-flight state, while
[PaymentUriController](qml/controllers/paymenturicontroller.h) coordinates
window-scoped presentation policy and navigation declaratively in
[MainWindow.qml](qml/pages/MainWindow.qml):

```qml
PaymentUriController {
    id: paymentRoute

    handler: ApplicationModels.paymentUriHandler
    enabled: appWindow.menuNavigationEnabled && !appWindow.shutdownInProgress
    walletAvailable: appWindow.walletAvailableForUi
    noWallet: shellReady && !ApplicationModels.walletManager.isWalletLoaded
        && !ApplicationModels.walletManager.walletLoadInProgress
        && !appWindow.activeDesktopShell.walletSelectionOpen
    modalOverlayActive: appWindow.modalOverlayActive
        || (appWindow.activeDesktopShell !== null && appWindow.activeDesktopShell.walletSelectionOpen)
    openWallets: appWindow.desktopWalletMode ? ApplicationModels.walletManager.openWallets : []
    sendVisible: page !== null && page.visible
    sendReady: page !== null && page.paymentRequestReady

    onShowWalletDisabled: paymentUriWalletDisabledPopup.open()
    onShowNoWallet: paymentUriNoWalletPopup.open()
    onHideNoWallet: paymentUriNoWalletPopup.close()
    onNavigateToSend: appWindow.activeDesktopShell.openSend()
    onDeliver: (uri) => paymentRoute.page.applyPaymentRequest(uri, qsTr("command line"))
}
```

This split keeps QML free of imperative routing functions, multi-object signal
chains and `Qt.callLater` state-sync loops; allows every routing transition,
interruption and retry edge case to be tested deterministically in C++ without
constructing a `QQuickWindow`; and gives `qmllint` and the QML compiler exact
static types.

## Concurrency and off-GUI ownership

All Bitcoin Core interface calls (`interfaces::Node`, `interfaces::Chain`,
`interfaces::Wallet`, `interfaces::WalletLoader`) and persistent `QSettings` /
file I/O run off the Qt GUI thread.

### Execution primitives

- **`execution::Executor`** ([qml/executor.h](qml/executor.h)): minimal
  abstract posting interface (`bool post(std::function<void()> task)`).
  Decouples models and tests (`ManualExecutor` in
  [test/mocks/manualexecutor.h](test/mocks/manualexecutor.h)) from concrete
  threading. Also provides `execution::DropOffGui(Executor&, T)` for
  fire-and-forget off-GUI destruction of large UI buffers whose teardown would
  hitch the GUI thread.
- **`execution::ThreadPool`** ([qml/threadpool.h](qml/threadpool.h),
  [qml/threadpool.cpp](qml/threadpool.cpp)): single application-owned elastic
  thread pool constructed in [qml/bitcoin.cpp](qml/bitcoin.cpp) after
  `interfaces::Init`/`Node`/`Chain`, so reverse-order RAII destruction always
  drains and joins worker threads while Core objects remain alive. Grows on
  demand when workers block (external signer, rescan, disk I/O), reaps idle
  threads on worker threads or during `stopAndJoin()` (never `join()` on the
  GUI thread) and configures an 8 MiB stack on macOS.
- **`execution::Strand`** ([qml/strand.h](qml/strand.h),
  [qml/strand.cpp](qml/strand.cpp)): FIFO serialized `Executor` adapter layered
  over `ThreadPool`. Provides non-blocking `post()`, `close()`,
  `whenDrained()` and `onCurrentThread()` for single-writer invariants.
- **`execution::AsyncTask`** ([qml/asynctask.h](qml/asynctask.h)):
  GUI-thread-only single-flight async task controller with three explicit
  policies:
  - `SingleFlightPolicy::RejectIfBusy`: one-shot user mutations (wallet
    load/create/migrate, encrypt, backup, bump, sign, external signer
    approval).
  - `SingleFlightPolicy::CancelPrevious`: latest-wins queries and previews (fee
    estimation, PSBT refresh, external signer probe).
  - `SingleFlightPolicy::Coalesce`: backend notification refreshes (node
    status, peers, bans, balance, addresses, coins, wallet list).
  Discarded results from `cancel()` or `stop()` are destroyed on the worker
  thread so heavy or Core-owning values never tear down on the GUI thread.
- **`guithread::PostToGui`** ([qml/guithread.h](qml/guithread.h)): single
  shared `QCoreApplication::instance()` bridge (no per-task `QObject`
  allocations).
- **`listdiff::SyncRows`** ([qml/models/listdiff.h](qml/models/listdiff.h)):
  incremental `QAbstractListModel` diffing (`beginInsertRows`,
  `beginRemoveRows`, `layoutChanged` with `changePersistentIndexList`,
  `dataChanged`), replacing full `beginResetModel()` resets so QML views keep
  delegates, scroll position and inline editor focus.

### Sole-owner gateways

QML models do not own raw `interfaces::Node&`, `interfaces::Chain&`,
`interfaces::Wallet*`, `interfaces::WalletLoader*` or direct `QSettings`
handles:

- **`NodeSession`** ([qml/nodesession.h](qml/nodesession.h),
  [qml/nodesession.cpp](qml/nodesession.cpp)): sole owner of
  `interfaces::Node&` access for QML models. Owns the serialized `strand()` for
  node queries and mutations and a separate strand for `requestRpcStop()` so a
  blocked query cannot delay the console stop command.
  [QmlInitExecutor](qml/initexecutor.h) waits for `close()` to disconnect
  registered handlers and drain both strands before calling `appShutdown()`.
- **`WalletSession`** ([qml/walletsession.h](qml/walletsession.h),
  [qml/walletsession.cpp](qml/walletsession.cpp)): sole owner of one open
  `std::unique_ptr<interfaces::Wallet>`. Serializes all Core wallet access FIFO
  on `strand()` and caches immutable startup capabilities off-GUI at creation
  time. During `close(remove_wallet, on_closed)`, disconnects registered
  handlers, optionally calls `wallet->remove()`, and destroys
  `interfaces::Wallet` on `strand()` before notifying the GUI thread.
- **`PreferencesStore`** ([qml/models/preferencesstore.h](qml/models/preferencesstore.h),
  [qml/models/preferencesstore.cpp](qml/models/preferencesstore.cpp)):
  each store serializes access to one settings identity on its own strand
  using the application pool. [GlobalPreferences](qml/models/globalpreferences.h)
  loads the shared palette, text scale and reduced motion before onboarding.
  These survive network switches and per-chain resets.
  [NetworkPreferences](qml/models/networkpreferences.h) owns the active
  chain's display unit, money font, amount privacy, explorer URLs and GUI
  language fallback. [WalletPreferences](qml/models/walletpreferences.h)
  scopes wallet-specific keys within the chain store.
  [RuntimeNodeSettings](qml/models/runtimenodesettings.h) coordinates Core
  commands and readback on the chain preferences strand.

Static ownership rules — prohibiting raw Core interface member fields outside
gateways, direct `QSettings` outside `PreferencesStore` and startup helpers,
and transitional or unsafe raw accessors — are enforced by
[ci/lint/check_core_interface_access.py](ci/lint/check_core_interface_access.py).

## Declarative QML, static typing and AOT compilation

- **Prefer typed properties and declarative bindings** over untyped properties
  and imperative signal-handler chains.
- **Keep conditional workflows and state machines in C++ controllers**
  (`qml/controllers/`), not in QML JavaScript.
- **Avoid JavaScript closures, dynamic property lookups and `property var`**
  wherever a concrete QML or C++ type can be used.
- **Do not mirror C++ collections in QML JavaScript.** Never copy a C++ list
  into a QML `ListModel` via `.append()` or `.remove()`. Expose a C++
  `QAbstractListModel` with incremental row notifications (`listdiff::SyncRows`)
  instead.
- **Reserve `Qt.callLater` for genuine Qt Quick layout, focus or scroll timing**
  that has no declarative equivalent. Never use `Qt.callLater` or a
  zero-interval `Timer` to synchronize model or controller state, coalesce
  backend requests or paper over handler ordering — fix the C++ model or
  controller interface instead. Never pass unguarded anonymous closures
  (`Qt.callLater(function() { ... })`), which are not deduplicated and can fire
  after item destruction on Qt 6.2.
- **Keep C++ QML type metadata in sync.** Register C++ types cleanly and keep
  [cmake/qmltypes.h](cmake/qmltypes.h) and
  [ApplicationModels](qml/applicationmodels.h) aligned with `RegisterQmlTypes()`
  as documented in [doc/qml-lint.md](doc/qml-lint.md).
- **Write QML ready for ahead-of-time (AOT) compilation.** Qt's QML compiler
  (`qmlcachegen` via `qt6_add_qml_module()`) compiles bindings and functions to
  native C++ only when every involved type is statically known; otherwise it
  falls back to bytecode interpretation or runtime JIT compilation. Application
  QML is compiled ahead-of-time via `qt6_add_qml_module()` in
  [cmake/BitcoinQml.cmake](cmake/BitcoinQml.cmake) with runtime cache policy
  configured by `ConfigureQmlCachePolicy()`
  ([qml/qmlcachepolicy.h](qml/qmlcachepolicy.h)), while `qmllint` enforces
  static type checks on Qt 6.10. Preserve strict type discipline so `qmllint`
  stays clean across Qt 6.2, 6.4 and 6.10+ and bindings remain AOT-compilable.

## Testing strategy by layer

Match the test target to the layer under change:

- **Models (`qml/models/`)**: deterministic C++ unit tests in
  `bitcoinqml_unit_tests` ([test/CMakeLists.txt](test/CMakeLists.txt)) using
  `ManualExecutor` and mock Core interfaces. Verify off-GUI execution,
  `AsyncTask` single-flight policies, error handling, incremental list diffing
  and clean shutdown draining without sleeps or a running node.
- **UI controllers (`qml/controllers/`)**:
  - Keep UI controllers Qt-only (Bitcoin Core–free) so exhaustive state-machine
    coverage — every transition, sequencing rule, interruption and retry — runs
    deterministically and window-free in `bitcoinqml_unit_tests`.
  - Compile and register the real C++ controller directly into
    `bitcoinqml_qmltests` (as
    [qml/controllers/paymenturicontroller.cpp](qml/controllers/paymenturicontroller.cpp)
    and [qml/paymenturihandler.cpp](qml/paymenturihandler.cpp) already do in
    [test/CMakeLists.txt](test/CMakeLists.txt)) rather than maintaining
    duplicate mock controllers. Keep controller QML tests thin (typed wiring
    and smoke coverage only) and keep page-level QML tests decoupled from
    controllers.
- **Views and controls (`qml/pages/`, `qml/components/`, `qml/controls/`)**:
  focused `tst_*.qml` suites in `bitcoinqml_qmltests` covering visual bindings,
  keyboard and focus behavior, responsive layout and design-system checks.
  Isolate singletons and mock fixtures per `QQmlEngine`, guard bindings against
  child-destruction order, and keep QML tests warning-free on Qt 6.3+.
- **End-to-end wiring and process boundaries**: C++ real-node integration tests
  (`bitcoinqml_integration_tests` under `test/integration/`) own live
  UI-to-model-to-Core behavior. Python functional tests (`test/functional/`)
  are reserved for process boundaries (startup, restart, onboarding, multi-node,
  legacy compatibility, external signers, native dialogs, command-line
  arguments and shutdown). See
  [doc/integration-testing.md](doc/integration-testing.md).

## Naming and lifecycle boundaries (`WalletManager`)

[WalletManager](qml/walletmanager.h) (formerly `WalletQmlController`, named
after Bitcoin Core Qt Widgets' `WalletController`) owns the open-wallet
registry and serialized multi-wallet lifecycle: `openWallets` (backed by the
incremental `QAbstractListModel` `OpenWalletsModel` in
[qml/walletmanager.h](qml/walletmanager.h)), `selectedWallet`, load, create,
import, migrate, close, unload, `beginShutdown()`/`walletsDrained()`, display
names and `WalletListModel` status publishing — all serialized on one
`m_lifecycle_strand`.

Naming and boundary conventions:

- **`WalletManager` naming:** reflects its multi-wallet lifecycle and registry
  domain role, separates it cleanly from single-wallet
  [WalletQmlModel](qml/models/walletqmlmodel.h), and reserves the `Controller`
  suffix and `qml/controllers/` exclusively for Qt-only (Bitcoin Core–free) UI
  controllers.
- **Keep the serialized core together:** open, close, load, import, migrate and
  unload share one `m_lifecycle_strand` and must remain under one owner rather
  than splitting lifecycle state across competing objects. Keep stateless
  parsers and I/O helpers (such as [backupio.h](qml/models/backupio.h)) outside
  it.
- **Move UI navigation relays into UI controllers:** the three UI navigation
  relay methods and signals currently on `WalletManager`
  (`requestOpenWalletSettings`, `requestOpenReceive`,
  `requestClosePaymentRequestDetail`) belong in Core-free UI controllers under
  `qml/controllers/` so the wallet manager stays completely independent of view
  navigation.

## What to reject in review

Reject changes that introduce:

- Direct `interfaces::Node`, `interfaces::Chain`, `interfaces::Wallet`,
  `interfaces::WalletLoader` or `QSettings` calls on the GUI thread, or raw
  Core interface members outside `NodeSession`, `WalletSession` and
  `PreferencesStore`.
- Worker thread joins, synchronous disk/IPC waits, or Core-owning/heavy object
  destruction on the GUI thread.
- Models in `qml/models/` that depend on view state (visibility, active page,
  popups, animations, window chrome) or `QtQuick` visual items.
- UI controllers in `qml/controllers/` that include Bitcoin Core headers or
  hold references to QML view items instead of binding typed inputs and
  emitting signals.
- Multi-step conditional workflows, state machines or imperative routing chains
  implemented in QML JavaScript instead of a C++ controller.
- Untyped `property var`, dynamic property lookups, JavaScript closures or QML
  `ListModel` mirrors of C++ collections where typed properties and a C++
  `QAbstractListModel` with `listdiff::SyncRows` belong.
- `Qt.callLater` or zero-interval `Timer`s used to synchronize model/controller
  state or coalesce backend work, or unguarded anonymous
  `Qt.callLater(function() { ... })` closures.
- Full `beginResetModel()` resets where incremental `listdiff::SyncRows`
  updates preserve delegates, scroll position and focus.
- Duplicate mock controllers in `bitcoinqml_qmltests` when the real Core-free
  C++ controller can compile directly into the test target.
- C++ QML registrations or context properties out of sync with
  `cmake/qmltypes.h` and `ApplicationModels`, or QML that breaks `qmllint` or
  Qt 6.2 compatibility.

## Keeping this file current

- Add a rule when an architectural decision settles or the same review
  correction comes up twice. Write it as something a reviewer can check.
- Prefer automated enforcement in
  [check_core_interface_access.py](ci/lint/check_core_interface_access.py),
  `qmllint`, or unit tests over prose alone.
- Keep one-off exceptions next to the code that needs them, with a comment
  explaining why.
- When code and this file disagree on a settled rule, fix whichever is wrong in
  the same change.
