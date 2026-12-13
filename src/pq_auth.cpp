// Distributed under the MIT software license, see the accompanying file COPYING.
#include <pq_auth.h>

#include <chainparams.h>
#include <consensus/hybrid_block.h>
#include <hash.h>
#include <random.h>
#include <util/system.h>

#ifndef WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NO_RANDOMIZED_API
#define MLD_CONFIG_NO_KEYPAIR_API
#define MLD_CONFIG_NO_SIGN_API
#include <mldsa-native/mldsa/mldsa_native.h>

namespace pq {
namespace {
constexpr char CONTEXT[] = "Reliquiae/PQTest/PeerProof/v1";

std::string Identity(Span<const uint8_t> pub)
{
    auto hash = TaggedHash("Reliquiae/PQTest/PeerKey/v1");
    hash.write(AsBytes(pub));
    return HexStr(hash.GetSHA256());
}

uint256 Digest(const uint256& transcript, const uint256& roster, uint8_t role, Span<const uint8_t> pub)
{
    auto hash = TaggedHash(CONTEXT);
    hash << transcript << roster << role;
    hash.write(AsBytes(pub));
    return hash.GetSHA256();
}

bool LoadKey(const fs::path& path, SigningKey& key)
{
#ifndef WIN32
    // Exclusive creation even under -sysperms. Fail closed on unsafe or torn files.
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    const bool create = fd >= 0;
    if (!create && errno == EEXIST) fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    const bool safe = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
                      !(st.st_mode & 0077) && st.st_nlink == 1;
    FILE* file = safe ? fdopen(fd, create ? "wb" : "rb") : nullptr;
    if (!file) {
        close(fd);
        return false;
    }
#else
    // Windows inherits the data directory ACL.
    FILE* file = fsbridge::fopen(path, "wbx");
    const bool create = file != nullptr;
    if (!create) file = fsbridge::fopen(path, "rb");
    if (!file) return false;
#endif
    bool ok;
    if (create) {
        key.schnorr.MakeNewKey(true);
        GetStrongRandBytes(key.ml_seed.data(), 32);
        ok = fwrite(key.schnorr.begin(), 1, 32, file) == 32 &&
             fwrite(key.ml_seed.data(), 1, 32, file) == 32 && FileCommit(file);
    } else {
        Key scalar;
        ok = fread(scalar.data(), 1, 32, file) == 32 && fread(key.ml_seed.data(), 1, 32, file) == 32 &&
             fgetc(file) == EOF && !ferror(file);
        if (ok) key.schnorr.Set(scalar.begin(), scalar.end(), true);
    }
    return fclose(file) == 0 && ok && key.schnorr.IsValid();
}
} // namespace

AuthPolicy::AuthPolicy(const CChainParams& params, const ArgsManager& args)
{
    const auto& federation = params.GetConsensus().block_federation.value();
    roster = hybrid_block::Commitment(federation).value();
    require = args.GetBoolArg("-pqrequireauth", false);
    for (const auto& pin : args.GetArgs("-pqpeer")) {
        if (pin.size() != 64 || !IsHex(pin)) throw std::runtime_error("Invalid -pqpeer commitment");
        pins.insert(HexStr(ParseHex(pin)));
    }
    member = args.IsArgSet("-pqmember");
    const auto slot = args.GetArg("-pqmember", "");
    // Separate PUBLIC test credentials, pinned one-to-one to the ordered C2a roster.
    for (uint32_t i = 0; i < federation.signers.size(); ++i) {
        SigningKey fixture;
        const auto scalar = (TaggedHash("Reliquiae/PQTest/MemberEC/v1") << roster << i).GetSHA256();
        fixture.schnorr.Set(scalar.begin(), scalar.end(), true);
        const auto seed = (TaggedHash("Reliquiae/PQTest/MemberML/v1") << roster << i).GetSHA256();
        std::copy(seed.begin(), seed.end(), fixture.ml_seed.begin());
        std::array<uint8_t, PUBLIC_SIZE> keys;
        if (!fixture.Public(Span{keys}.first(32), Span{keys}.subspan(32))) throw std::runtime_error("Invalid test credential");
        members.insert(Identity(keys));
        if (member && slot == std::to_string(i)) local = fixture;
    }
    if (member && !local.schnorr.IsValid()) throw std::runtime_error("Invalid -pqmember slot (expected 0..3)");
    if (!args.GetBoolArg("-pqidentity", true)) {
        if (member) throw std::runtime_error("-pqmember requires -pqidentity");
        return;
    }
    if (!member && !LoadKey(args.GetDataDirNet() / "pqidentity.key", local)) {
        throw std::runtime_error("Cannot create or read private pqidentity.key (expected owner-only permissions)");
    }
    if (!local.Public(Span{pub}.first(32), Span{pub}.subspan(32))) throw std::runtime_error("Invalid pqtest key");
    identity = Identity(pub);
}

bool AuthPolicy::Prove(const uint256& transcript, uint8_t role, Span<uint8_t> proof) const
{
    if (proof.size() != PROOF_SIZE) return false;
    if (identity.empty()) {
        std::fill(proof.begin(), proof.end(), 0);
        return true;
    }
    std::copy(pub.begin(), pub.end(), proof.begin());
    return local.Sign(Digest(transcript, roster, role, pub), CONTEXT,
                      proof.subspan(PUBLIC_SIZE, 64), proof.last(hybrid::ML_SIGNATURE_BYTES));
}

bool AuthPolicy::Check(const uint256& transcript, uint8_t role, Span<const uint8_t> proof,
                       std::string& peer, bool& verified) const
{
    if (proof.size() != PROOF_SIZE) return false;
    // Only the canonical absent proof can skip signature checks. A failed
    // signature or pin match never becomes an anonymous connection.
    if (std::all_of(proof.begin(), proof.end(), [](uint8_t b) { return b == 0; })) {
        peer.clear();
        verified = false;
        return !member && !require && pins.empty();
    }
    const auto keys = proof.first(PUBLIC_SIZE);
    const auto id = Identity(keys);
    const bool listed = members.count(id);
    const bool pinned = pins.count(id);
    if (id == identity) return false;
    // Members accept the roster plus operator pins; other nodes with pins accept only those pins.
    if (member ? !(listed || pinned) : (!pins.empty() && !pinned)) return false;
    const bool trusted = listed || pinned;
    if (require && !trusted) return false;
    const auto digest = Digest(transcript, roster, role, keys);
    if (!XOnlyPubKey{keys.first(32)}.VerifySchnorr(digest, proof.subspan(PUBLIC_SIZE, 64)) ||
        PQCP_MLDSA_NATIVE_MLDSA65_verify(proof.data() + PUBLIC_SIZE + 64, digest.begin(), 32,
            reinterpret_cast<const uint8_t*>(CONTEXT), sizeof(CONTEXT) - 1, keys.data() + 32) != 0) return false;
    peer = id;
    verified = trusted;
    return true;
}
} // namespace pq
