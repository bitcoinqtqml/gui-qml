// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <qml/models/psbtqmlmodel.h>
#include <qml/threadpool.h>
#include <qml/walletsession.h>
#include <test/mocks/mocknode.h>
#include <test/mocks/mockwallet.h>
#include <test/mocks/testsession.h>

#include <addresstype.h>
#include <chainparams.h>
#include <key.h>
#include <key_io.h>
#include <node/types.h>
#include <primitives/transaction.h>
#include <psbt.h>
#include <script/script.h>
#include <script/signingprovider.h>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>

#include <atomic>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
const auto VALID_MAINNET_ADDRESS = QStringLiteral("1BoatSLRHtKNngkdXEeobR76b53LETtpyT");

class PsbtTestWallet : public StubWallet
{
public:
    CTransactionRef parent_tx;
    CTransactionRef getTx(const Txid& txid) override
    {
        if (QThread::currentThread() == QCoreApplication::instance()->thread()) saw_gui_thread.store(true);
        return parent_tx && parent_tx->GetHash() == txid ? parent_tx : nullptr;
    }

    bool external_signer{false};
    bool hasExternalSigner() override { return external_signer; }
    std::atomic<bool> saw_parent_when_signing{false};
    bool private_keys_disabled{false};
    std::vector<bool> sign_args;
    std::atomic<bool> saw_gui_thread{false};

    std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                              size_t* n_signed,
                                              PartiallySignedTransaction& psbt,
                                              bool& complete) override
    {
        if (QThread::currentThread() == QCoreApplication::instance()->thread()) {
            saw_gui_thread.store(true);
        }
        sign_args.push_back(options.sign);
        if (options.sign && !psbt.inputs.empty()) {
            saw_parent_when_signing.store(psbt.inputs[0].non_witness_utxo != nullptr);
        }
        if (n_signed) {
            *n_signed = 1;
        }
        complete = false;
        return std::nullopt;
    }

    bool privateKeysDisabled() override { return private_keys_disabled; }
};

PartiallySignedTransaction MakeUnsignedPsbt()
{
    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    tx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));

    PartiallySignedTransaction psbt{tx, /*version=*/2};
    psbt.inputs[0].witness_utxo = CTxOut{2'000, CScript{}};
    return psbt;
}

PartiallySignedTransaction MakeCompletePsbt()
{
    CMutableTransaction previous_tx;
    previous_tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 0});
    previous_tx.vout.emplace_back(2'000, CScript{} << OP_DROP << OP_TRUE);
    const CTransactionRef previous{MakeTransactionRef(previous_tx)};

    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{previous->GetHash(), 0});
    tx.vout.emplace_back(1'500, GetScriptForDestination(DecodeDestination(VALID_MAINNET_ADDRESS.toStdString())));

    PartiallySignedTransaction psbt{tx, /*version=*/2};
    psbt.inputs[0].non_witness_utxo = previous;
    psbt.inputs[0].final_script_sig = CScript{} << std::vector<unsigned char>{};
    return psbt;
}

std::optional<PartiallySignedTransaction> DecodeRawPsbt(const QString& path)
{
    QFile file{path};
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    const QByteArray bytes{file.readAll()};
    std::vector<std::byte> raw;
    raw.reserve(bytes.size());
    for (const char byte : bytes) {
        raw.push_back(static_cast<std::byte>(static_cast<unsigned char>(byte)));
    }

    const auto psbt{DecodeRawPSBT(std::span<const std::byte>{raw.data(), raw.size()})};
    if (!psbt) {
        return std::nullopt;
    }
    return *psbt;
}
} // namespace

class PsbtQmlModelTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void loadsRawAndBase64Psbt();
    void invalidFileSetsErrorAndClearResetsState();
    void loadPsbtRejectsSpecialAndOversizedFiles();
    void loadPsbtHandlesMultiChunkAndExactLimitFiles();
    void signUsesInjectedWallet();
    void savePreservesPsbtMetadata();
    void broadcastsCompletePsbt();
    void verifiesMissingParentWithoutChangingDocument();
    void unsignedCountUsesVerifiedInputs();
    void recoveredParentsStayLocal_data();
    void recoveredParentsStayLocal();
};

void PsbtQmlModelTests::initTestCase()
{
    SelectParams(ChainType::MAIN);
}

void PsbtQmlModelTests::loadsRawAndBase64Psbt()
{
    execution::ThreadPool pool;
    auto session = WalletSession::Create(pool, std::make_unique<PsbtTestWallet>());
    PsbtQmlModel model{session, nullptr};
    const PartiallySignedTransaction psbt{MakeUnsignedPsbt()};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString raw_path{temp_dir.filePath(QStringLiteral("raw.psbt"))};
    QCOMPARE(PsbtQmlModel::SavePsbtToFile(psbt, raw_path), QString{});
    QCOMPARE(model.loadFromFile(raw_path), QString{});
    QVERIFY(model.loaded());
    QTRY_VERIFY(model.canSign());
    QCOMPARE(model.couldSignInputCount(), 1);
    QCOMPARE(model.unsignedInputCount(), 1);

    const QString base64_path{temp_dir.filePath(QStringLiteral("base64.psbt"))};
    QFile base64_file{base64_path};
    QVERIFY(base64_file.open(QIODevice::WriteOnly));
    const QByteArray base64{PsbtQmlModel::SerializePsbtRaw(psbt).toBase64()};
    QCOMPARE(base64_file.write(base64), base64.size());
    base64_file.close();

    model.clear();
    QCOMPARE(model.loadFromFile(base64_path), QString{});
    QVERIFY(model.loaded());
    QTRY_COMPARE(model.unsignedInputCount(), 1);
    model.detachWallet();
    session->close();
}

void PsbtQmlModelTests::invalidFileSetsErrorAndClearResetsState()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("invalid.psbt"))};
    QFile file{path};
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("not a psbt"), 10LL);
    file.close();

    PsbtQmlModel model{nullptr, nullptr};
    QVERIFY(!model.loadFromFile(path).isEmpty());
    QVERIFY(!model.loaded());
    QVERIFY(!model.error().isEmpty());

    model.clear();
    QVERIFY(model.error().isEmpty());
    QVERIFY(model.status().isEmpty());
}

void PsbtQmlModelTests::signUsesInjectedWallet()
{
    execution::ThreadPool pool;
    auto wallet_ptr = std::make_unique<PsbtTestWallet>();
    auto* wallet = wallet_ptr.get();
    auto session = WalletSession::Create(pool, std::move(wallet_ptr));
    PsbtQmlModel model{session, nullptr};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("unsigned.psbt"))};
    QCOMPARE(PsbtQmlModel::SavePsbtToFile(MakeUnsignedPsbt(), path), QString{});
    QCOMPARE(model.loadFromFile(path), QString{});
    QTRY_VERIFY(model.canSign());

    model.sign();
    QTRY_VERIFY(model.status().contains(QStringLiteral("Signed 1 input")));
    QCOMPARE(wallet->sign_args, std::vector<bool>({false, true, false}));
    QVERIFY(!wallet->saw_gui_thread.load());
    model.detachWallet();
    session->close();
}

void PsbtQmlModelTests::savePreservesPsbtMetadata()
{
    PartiallySignedTransaction psbt{MakeUnsignedPsbt()};
    psbt.unknown[{0x50}] = {0x01};
    psbt.inputs[0].unknown[{0x51}] = {0x02};
    psbt.outputs[0].unknown[{0x52}] = {0x03};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString source_path{temp_dir.filePath(QStringLiteral("source.psbt"))};
    const QString saved_path{temp_dir.filePath(QStringLiteral("saved.psbt"))};
    QCOMPARE(PsbtQmlModel::SavePsbtToFile(psbt, source_path), QString{});

    PsbtQmlModel model{nullptr, nullptr};
    QCOMPARE(model.loadFromFile(source_path), QString{});
    QCOMPARE(model.saveToFile(saved_path), QString{});

    const auto saved{DecodeRawPsbt(saved_path)};
    QVERIFY(saved.has_value());
    QCOMPARE(saved->unknown, psbt.unknown);
    QCOMPARE(saved->inputs[0].unknown, psbt.inputs[0].unknown);
    QCOMPARE(saved->outputs[0].unknown, psbt.outputs[0].unknown);
}

void PsbtQmlModelTests::verifiesMissingParentWithoutChangingDocument()
{
    execution::ThreadPool pool;
    auto wallet = std::make_unique<PsbtTestWallet>();
    auto* observed = wallet.get();
    auto psbt = MakeCompletePsbt();
    wallet->parent_tx = std::move(psbt.inputs[0].non_witness_utxo);
    auto session = WalletSession::Create(pool, std::move(wallet));
    PsbtQmlModel model{session, nullptr};
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("finalized.psbt"));
    QCOMPARE(PsbtQmlModel::SavePsbtToFile(psbt, path), QString{});
    QCOMPARE(model.loadFromFile(path), QString{});
    QTRY_VERIFY(model.complete());
    QVERIFY(!observed->saw_gui_thread.load());
    QCOMPARE(PsbtQmlModel::SerializePsbtRaw(*model.psbt()), PsbtQmlModel::SerializePsbtRaw(psbt));
    model.clear();
    QVERIFY(!model.canBroadcast());
    model.detachWallet();
    session->close();
}

void PsbtQmlModelTests::unsignedCountUsesVerifiedInputs()
{
    ECC_Context ecc;
    CKey key;
    key.MakeNewKey(true);
    FillableSigningProvider provider;
    QVERIFY(provider.AddKey(key));

    // Sign with both prevouts available, leaving the Taproot input unfinalized.
    const auto base = MakeCompletePsbt();
    auto tx = *base.GetUnsignedTx();
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 1});
    PartiallySignedTransaction psbt{tx, /*version=*/2};
    psbt.inputs[0] = base.inputs[0];
    const WitnessV1Taproot output{XOnlyPubKey{key.GetPubKey()}};
    psbt.inputs[1].witness_utxo = CTxOut{2'000, GetScriptForDestination(output)};
    const auto data = PrecomputePSBTData(psbt);
    QVERIFY(data.has_value());
    QVERIFY(SignPSBTInput(provider, psbt, 1, &*data, {.finalize = false}).has_value());
    QVERIFY(!psbt.inputs[1].m_tap_key_sig.empty());
    QVERIFY(psbt.inputs[1].final_script_witness.empty());

    // Only the verification copy can finalize input 1 after parent recovery.
    execution::ThreadPool pool;
    auto wallet = std::make_unique<PsbtTestWallet>();
    wallet->parent_tx = std::move(psbt.inputs[0].non_witness_utxo);
    auto session = WalletSession::Create(pool, std::move(wallet));
    PsbtQmlModel model{session, nullptr};
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("mixed.psbt"));
    QCOMPARE(PsbtQmlModel::SavePsbtToFile(psbt, path), QString{});
    QCOMPARE(model.loadFromFile(path), QString{});
    QTRY_VERIFY(model.complete());
    QCOMPARE(model.unsignedInputCount(), 0);
    QCOMPARE(CountPSBTUnsignedInputs(*model.psbt()), size_t{1});
    QVERIFY(!model.psbt()->inputs[0].non_witness_utxo);
    model.detachWallet();
    session->close();
}

void PsbtQmlModelTests::recoveredParentsStayLocal_data()
{
    QTest::addColumn<bool>("external");
    QTest::newRow("local") << false;
    QTest::newRow("external") << true;
}

void PsbtQmlModelTests::recoveredParentsStayLocal()
{
    QFETCH(bool, external);
    execution::ThreadPool pool;
    auto wallet = std::make_unique<PsbtTestWallet>();
    auto* observed = wallet.get();
    wallet->external_signer = external;
    const auto base = MakeCompletePsbt();
    wallet->parent_tx = base.inputs[0].non_witness_utxo;
    auto tx = *base.GetUnsignedTx();
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 1});
    PartiallySignedTransaction psbt{tx, /*version=*/2};
    psbt.inputs[0].final_script_sig = base.inputs[0].final_script_sig;
    psbt.inputs[1].witness_utxo = CTxOut{2'000, CScript{}};

    auto session = WalletSession::Create(pool, std::move(wallet));
    PsbtQmlModel model{session, nullptr};
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("partial.psbt"));
    QCOMPARE(PsbtQmlModel::SavePsbtToFile(psbt, path), QString{});
    QCOMPARE(model.loadFromFile(path), QString{});
    QTRY_VERIFY(model.canSign());
    model.sign();
    QTRY_VERIFY(model.status().contains(QStringLiteral("Signed 1 input")));
    QCOMPARE(observed->saw_parent_when_signing.load(), !external);
    QVERIFY(!observed->saw_gui_thread.load());
    QVERIFY(!model.psbt()->inputs[0].non_witness_utxo);
    QVERIFY(model.psbt()->inputs[0].witness_utxo.IsNull());
    QCOMPARE(model.saveToFile(path), QString{});
    const auto saved = DecodeRawPsbt(path);
    QVERIFY(saved.has_value());
    QCOMPARE(PsbtQmlModel::SerializePsbtRaw(*saved), PsbtQmlModel::SerializePsbtRaw(psbt));
    model.detachWallet();
    session->close();
}

void PsbtQmlModelTests::broadcastsCompletePsbt()
{
    MockNode node;
    std::atomic<bool> broadcast_on_gui{false};
    node.broadcast_transaction_fn = [&broadcast_on_gui](CTransactionRef, CAmount, CFeeRate, std::string&) {
        if (QThread::currentThread() == QCoreApplication::instance()->thread()) {
            broadcast_on_gui.store(true);
        }
        return node::TransactionError::OK;
    };
    TestNodeSession ts{node};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("complete.psbt"))};
    QCOMPARE(PsbtQmlModel::SavePsbtToFile(MakeCompletePsbt(), path), QString{});

    PsbtQmlModel model{nullptr, &ts.session};
    QCOMPARE(model.loadFromFile(path), QString{});
    QVERIFY(model.complete());
    QVERIFY(model.canBroadcast());

    model.broadcast();
    QTRY_VERIFY(model.status().startsWith(QStringLiteral("Transaction broadcast successfully.")));
    QCOMPARE(node.calls.broadcastTransaction.load(), 1);
    QVERIFY(!broadcast_on_gui.load());
}

void PsbtQmlModelTests::loadPsbtRejectsSpecialAndOversizedFiles()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    PartiallySignedTransaction psbt{MakeUnsignedPsbt()};

    // Directory must be rejected without attempting to open/read it.
    const QString dir_error{PsbtQmlModel::LoadPsbtFromFile(temp_dir.path(), psbt)};
    QVERIFY(dir_error.contains(QStringLiteral("not a regular file")));

#ifdef Q_OS_UNIX
    // Named pipe (FIFO) must be rejected without blocking on open().
    const QString fifo_path{temp_dir.filePath(QStringLiteral("pipe.psbt"))};
    const QByteArray fifo_native{QFile::encodeName(fifo_path)};
    QCOMPARE(::mkfifo(fifo_native.constData(), 0600), 0);
    QSemaphore fifo_done;
    std::atomic_bool fifo_finished{false};
    QString fifo_error;
    std::thread fifo_worker([&] {
        PartiallySignedTransaction worker_psbt{MakeUnsignedPsbt()};
        fifo_error = PsbtQmlModel::LoadPsbtFromFile(fifo_path, worker_psbt);
        fifo_finished.store(true, std::memory_order_release);
        fifo_done.release();
    });
    const auto cleanup_fifo = qScopeGuard([&] {
        if (!fifo_finished.load(std::memory_order_acquire)) {
            const int fd = ::open(fifo_native.constData(), O_WRONLY | O_NONBLOCK);
            if (fd >= 0) ::close(fd);
        }
        if (fifo_worker.joinable()) fifo_worker.join();
    });
    QVERIFY(fifo_done.tryAcquire(1, 5000));
    fifo_worker.join();
    QVERIFY(fifo_error.contains(QStringLiteral("not a regular file")));
#endif

    // Oversized file must be rejected before reading its contents.
    const QString large_path{temp_dir.filePath(QStringLiteral("large.psbt"))};
    QFile large_file{large_path};
    QVERIFY(large_file.open(QIODevice::WriteOnly));
    QVERIFY(large_file.resize(MAX_FILE_SIZE_PSBT + 1));
    large_file.close();
    const QString large_error{PsbtQmlModel::LoadPsbtFromFile(large_path, psbt)};
    QVERIFY(large_error.contains(QStringLiteral("must not exceed 100 MiB")));
}

void PsbtQmlModelTests::loadPsbtHandlesMultiChunkAndExactLimitFiles()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());

    // Valid PSBT larger than the 64 KiB read chunk size must load cleanly.
    PartiallySignedTransaction large_psbt{MakeUnsignedPsbt()};
    large_psbt.unknown[{0x50}] = std::vector<unsigned char>(70 * 1024, 0x42);
    const QString multichunk_path{temp_dir.filePath(QStringLiteral("multichunk.psbt"))};
    QCOMPARE(PsbtQmlModel::SavePsbtToFile(large_psbt, multichunk_path), QString{});
    QVERIFY(QFileInfo{multichunk_path}.size() > 64 * 1024);

    PartiallySignedTransaction loaded{MakeUnsignedPsbt()};
    QVERIFY(loaded.unknown.empty());
    QCOMPARE(PsbtQmlModel::LoadPsbtFromFile(multichunk_path, loaded), QString{});
    QCOMPARE(loaded.unknown, large_psbt.unknown);

    // Sparse file exactly at MAX_FILE_SIZE_PSBT must pass the size check and
    // fail only at PSBT decoding, while MAX_FILE_SIZE_PSBT + 1 hits the limit.
    const QString exact_path{temp_dir.filePath(QStringLiteral("exact.psbt"))};
    QFile exact_file{exact_path};
    QVERIFY(exact_file.open(QIODevice::WriteOnly));
    QVERIFY(exact_file.resize(MAX_FILE_SIZE_PSBT));
    exact_file.close();
    const QString exact_error{PsbtQmlModel::LoadPsbtFromFile(exact_path, loaded)};
    QVERIFY(!exact_error.isEmpty());
    QVERIFY(!exact_error.contains(QStringLiteral("must not exceed 100 MiB")));

    const QString over_path{temp_dir.filePath(QStringLiteral("over.psbt"))};
    QFile over_file{over_path};
    QVERIFY(over_file.open(QIODevice::WriteOnly));
    QVERIFY(over_file.resize(MAX_FILE_SIZE_PSBT + 1));
    over_file.close();
    const QString over_error{PsbtQmlModel::LoadPsbtFromFile(over_path, loaded)};
    QVERIFY(over_error.contains(QStringLiteral("must not exceed 100 MiB")));
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(PsbtQmlModelTests)
#else
QTEST_MAIN(PsbtQmlModelTests)
#endif
#include "test_psbtqmlmodel.moc"
