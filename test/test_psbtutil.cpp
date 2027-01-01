// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <QtTest/QtTest>

#include <qml/psbtutil.h>
#include <test/mocks/mockwallet.h>

#include <addresstype.h>
#include <chainparams.h>
#include <key.h>
#include <key_io.h>
#include <primitives/transaction.h>
#include <psbt.h>
#include <script/script.h>
#include <script/signingprovider.h>

#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>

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
        return parent_tx && parent_tx->GetHash() == txid ? parent_tx : nullptr;
    }

    bool external_signer{false};
    bool hasExternalSigner() override { return external_signer; }
    bool saw_parent_when_signing{false};

    std::optional<common::PSBTError> fillPSBT(const common::PSBTFillOptions& options,
                                              size_t* n_signed,
                                              PartiallySignedTransaction& psbt,
                                              bool& complete) override
    {
        if (options.sign && !psbt.inputs.empty()) {
            saw_parent_when_signing = psbt.inputs[0].non_witness_utxo != nullptr;
        }
        if (n_signed) {
            *n_signed = 1;
        }
        complete = false;
        return std::nullopt;
    }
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

class PsbtUtilTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void loadsRawAndBase64Psbt();
    void invalidFileReturnsError();
    void savePreservesPsbtMetadata();
    void verificationCopyRecoversMissingParentWithoutMutatingOriginal();
    void signWithWalletKeepsRecoveredParentsLocal_data();
    void signWithWalletKeepsRecoveredParentsLocal();
    void loadPsbtRejectsSpecialAndOversizedFiles();
    void loadPsbtHandlesMultiChunkAndExactLimitFiles();
};

void PsbtUtilTests::initTestCase()
{
    SelectParams(ChainType::MAIN);
}

void PsbtUtilTests::loadsRawAndBase64Psbt()
{
    const PartiallySignedTransaction psbt{MakeUnsignedPsbt()};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString raw_path{temp_dir.filePath(QStringLiteral("raw.psbt"))};
    QCOMPARE(psbt::SavePsbtToFile(psbt, raw_path), QString{});

    PartiallySignedTransaction loaded_raw{MakeCompletePsbt()};
    QCOMPARE(psbt::LoadPsbtFromFile(raw_path, loaded_raw), QString{});
    QCOMPARE(psbt::SerializePsbtRaw(loaded_raw), psbt::SerializePsbtRaw(psbt));

    const QString base64_path{temp_dir.filePath(QStringLiteral("base64.psbt"))};
    QFile base64_file{base64_path};
    QVERIFY(base64_file.open(QIODevice::WriteOnly));
    const QByteArray base64{psbt::SerializePsbtRaw(psbt).toBase64()};
    QCOMPARE(base64_file.write(base64), base64.size());
    base64_file.close();

    PartiallySignedTransaction loaded_b64{MakeCompletePsbt()};
    QCOMPARE(psbt::LoadPsbtFromFile(base64_path, loaded_b64), QString{});
    QCOMPARE(psbt::SerializePsbtRaw(loaded_b64), psbt::SerializePsbtRaw(psbt));
}

void PsbtUtilTests::invalidFileReturnsError()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString path{temp_dir.filePath(QStringLiteral("invalid.psbt"))};
    QFile file{path};
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("not a psbt"), 10LL);
    file.close();

    PartiallySignedTransaction psbt{MakeUnsignedPsbt()};
    const QString err{psbt::LoadPsbtFromFile(path, psbt)};
    QVERIFY(!err.isEmpty());
}

void PsbtUtilTests::savePreservesPsbtMetadata()
{
    PartiallySignedTransaction psbt{MakeUnsignedPsbt()};
    psbt.unknown[{0x50}] = {0x01};
    psbt.inputs[0].unknown[{0x51}] = {0x02};
    psbt.outputs[0].unknown[{0x52}] = {0x03};

    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    const QString saved_path{temp_dir.filePath(QStringLiteral("saved.psbt"))};
    QCOMPARE(psbt::SavePsbtToFile(psbt, saved_path), QString{});

    const auto saved{DecodeRawPsbt(saved_path)};
    QVERIFY(saved.has_value());
    QCOMPARE(saved->unknown, psbt.unknown);
    QCOMPARE(saved->inputs[0].unknown, psbt.inputs[0].unknown);
    QCOMPARE(saved->outputs[0].unknown, psbt.outputs[0].unknown);
}

void PsbtUtilTests::verificationCopyRecoversMissingParentWithoutMutatingOriginal()
{
    ECC_Context ecc;
    CKey key;
    key.MakeNewKey(true);
    FillableSigningProvider provider;
    QVERIFY(provider.AddKey(key));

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

    PsbtTestWallet wallet;
    wallet.parent_tx = std::move(psbt.inputs[0].non_witness_utxo);

    PartiallySignedTransaction verification = psbt::VerificationCopy(wallet, psbt);
    QVERIFY(verification.inputs[0].non_witness_utxo != nullptr);
    QVERIFY(psbt.inputs[0].non_witness_utxo == nullptr);
    CMutableTransaction finalized;
    QVERIFY(FinalizeAndExtractPSBT(verification, finalized));
    QCOMPARE(CountPSBTUnsignedInputs(psbt), size_t{1});
}

void PsbtUtilTests::signWithWalletKeepsRecoveredParentsLocal_data()
{
    QTest::addColumn<bool>("external");
    QTest::newRow("local") << false;
    QTest::newRow("external") << true;
}

void PsbtUtilTests::signWithWalletKeepsRecoveredParentsLocal()
{
    QFETCH(bool, external);
    PsbtTestWallet wallet;
    wallet.external_signer = external;
    const auto base = MakeCompletePsbt();
    wallet.parent_tx = base.inputs[0].non_witness_utxo;
    auto tx = *base.GetUnsignedTx();
    tx.vin.emplace_back(COutPoint{Txid::FromUint256(uint256::ONE), 1});
    PartiallySignedTransaction psbt{tx, /*version=*/2};
    psbt.inputs[0].final_script_sig = base.inputs[0].final_script_sig;
    psbt.inputs[1].witness_utxo = CTxOut{2'000, CScript{}};

    size_t signed_inputs{0};
    const auto err = psbt::SignWithWallet(wallet, psbt, signed_inputs);
    QVERIFY(!err.has_value());
    QCOMPARE(signed_inputs, size_t{1});
    QCOMPARE(wallet.saw_parent_when_signing, !external);
    QVERIFY(!psbt.inputs[0].non_witness_utxo);
    QVERIFY(psbt.inputs[0].witness_utxo.IsNull());
}

void PsbtUtilTests::loadPsbtRejectsSpecialAndOversizedFiles()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());
    PartiallySignedTransaction psbt{MakeUnsignedPsbt()};

    const QString dir_error{psbt::LoadPsbtFromFile(temp_dir.path(), psbt)};
    QVERIFY(dir_error.contains(QStringLiteral("not a regular file")));

#ifdef Q_OS_UNIX
    const QString fifo_path{temp_dir.filePath(QStringLiteral("pipe.psbt"))};
    const QByteArray fifo_native{QFile::encodeName(fifo_path)};
    QCOMPARE(::mkfifo(fifo_native.constData(), 0600), 0);
    QSemaphore fifo_done;
    std::atomic_bool fifo_finished{false};
    QString fifo_error;
    std::thread fifo_worker([&] {
        PartiallySignedTransaction worker_psbt{MakeUnsignedPsbt()};
        fifo_error = psbt::LoadPsbtFromFile(fifo_path, worker_psbt);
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

    const QString large_path{temp_dir.filePath(QStringLiteral("large.psbt"))};
    QFile large_file{large_path};
    QVERIFY(large_file.open(QIODevice::WriteOnly));
    QVERIFY(large_file.resize(MAX_FILE_SIZE_PSBT + 1));
    large_file.close();
    const QString large_error{psbt::LoadPsbtFromFile(large_path, psbt)};
    QVERIFY(large_error.contains(QStringLiteral("must not exceed 100 MiB")));
}

void PsbtUtilTests::loadPsbtHandlesMultiChunkAndExactLimitFiles()
{
    QTemporaryDir temp_dir;
    QVERIFY(temp_dir.isValid());

    PartiallySignedTransaction large_psbt{MakeUnsignedPsbt()};
    large_psbt.unknown[{0x50}] = std::vector<unsigned char>(70 * 1024, 0x42);
    const QString multichunk_path{temp_dir.filePath(QStringLiteral("multichunk.psbt"))};
    QCOMPARE(psbt::SavePsbtToFile(large_psbt, multichunk_path), QString{});
    QVERIFY(QFileInfo{multichunk_path}.size() > 64 * 1024);

    PartiallySignedTransaction loaded{MakeUnsignedPsbt()};
    QVERIFY(loaded.unknown.empty());
    QCOMPARE(psbt::LoadPsbtFromFile(multichunk_path, loaded), QString{});
    QCOMPARE(loaded.unknown, large_psbt.unknown);

    const QString exact_path{temp_dir.filePath(QStringLiteral("exact.psbt"))};
    QFile exact_file{exact_path};
    QVERIFY(exact_file.open(QIODevice::WriteOnly));
    QVERIFY(exact_file.resize(MAX_FILE_SIZE_PSBT));
    exact_file.close();
    const QString exact_error{psbt::LoadPsbtFromFile(exact_path, loaded)};
    QVERIFY(!exact_error.isEmpty());
    QVERIFY(!exact_error.contains(QStringLiteral("must not exceed 100 MiB")));

    const QString over_path{temp_dir.filePath(QStringLiteral("over.psbt"))};
    QFile over_file{over_path};
    QVERIFY(over_file.open(QIODevice::WriteOnly));
    QVERIFY(over_file.resize(MAX_FILE_SIZE_PSBT + 1));
    over_file.close();
    const QString over_error{psbt::LoadPsbtFromFile(over_path, loaded)};
    QVERIFY(over_error.contains(QStringLiteral("must not exceed 100 MiB")));
}

#ifdef BITCOINQML_NO_TEST_MAIN
#include <test/qt_test_registry.h>
BITCOINQML_REGISTER_QT_TEST(PsbtUtilTests)
#else
QTEST_MAIN(PsbtUtilTests)
#endif
#include "test_psbtutil.moc"
