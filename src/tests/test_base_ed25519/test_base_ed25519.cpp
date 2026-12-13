//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_ed25519.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests SHA512 against the FIPS 180-4 vectors and Python's hashlib (every padding boundary), Ed25519 against
 *           the test vectors of RFC 8032 section 7.1, refused tampering (message, signature, key, S >= L, a key off
 *           the curve), round trips with random keys, and from_hex().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/ed25519.h>
#include <mne/base/sha512.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstddef>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** A test vector of RFC 8032 section 7.1, in hex. */
struct Vector
{
    const char* name;
    const char* seed;
    const char* public_key;
    const char* message;
    const char* signature;
};

const std::vector<Vector>& rfc8032_vectors()
{
    static const std::vector<Vector> vectors{
        Vector{.name = "TEST 1",
               .seed = "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
               .public_key = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
               .message = "",
               .signature = "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46b"
                            "d25bf5f0595bbe24655141438e7a100b"},
        Vector{.name = "TEST 2",
               .seed = "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
               .public_key = "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
               .message = "72",
               .signature = "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c"
                            "387b2eaeb4302aeeb00d291612bb0c00"},
        Vector{.name = "TEST 3",
               .seed = "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
               .public_key = "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
               .message = "af82",
               .signature = "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc659"
                            "4a7c15e9716ed28dc027beceea1ec40a"},
        Vector{.name = "TEST 1024",
               .seed = "f5e5767cf153319517630f226876b86c8160cc583bc013744c6bf255f5cc0ee5",
               .public_key = "278117fc144c72340f67d0f2316e8386ceffbf2b2428c9c51fef7c597f1d426e",
               .message = "08b8b2b733424243760fe426a4b54908632110a66c2f6591eabd3345e3e4eb98fa6e264bf09efe12ee50f8f54e9f77b1"
                          "e355f6c50544e23fb1433ddf73be84d879de7c0046dc4996d9e773f4bc9efe5738829adb26c81b37c93a1b270b20329d"
                          "658675fc6ea534e0810a4432826bf58c941efb65d57a338bbd2e26640f89ffbc1a858efcb8550ee3a5e1998bd177e93a"
                          "7363c344fe6b199ee5d02e82d522c4feba15452f80288a821a579116ec6dad2b3b310da903401aa62100ab5d1a36553e"
                          "06203b33890cc9b832f79ef80560ccb9a39ce767967ed628c6ad573cb116dbefefd75499da96bd68a8a97b928a8bbc10"
                          "3b6621fcde2beca1231d206be6cd9ec7aff6f6c94fcd7204ed3455c68c83f4a41da4af2b74ef5c53f1d8ac70bdcb7ed1"
                          "85ce81bd84359d44254d95629e9855a94a7c1958d1f8ada5d0532ed8a5aa3fb2d17ba70eb6248e594e1a2297acbbb39d"
                          "502f1a8c6eb6f1ce22b3de1a1f40cc24554119a831a9aad6079cad88425de6bde1a9187ebb6092cf67bf2b13fd65f270"
                          "88d78b7e883c8759d2c4f5c65adb7553878ad575f9fad878e80a0c9ba63bcbcc2732e69485bbc9c90bfbd62481d9089b"
                          "eccf80cfe2df16a2cf65bd92dd597b0707e0917af48bbb75fed413d238f5555a7a569d80c3414a8d0859dc65a46128ba"
                          "b27af87a71314f318c782b23ebfe808b82b0ce26401d2e22f04d83d1255dc51addd3b75a2b1ae0784504df543af8969b"
                          "e3ea7082ff7fc9888c144da2af58429ec96031dbcad3dad9af0dcbaaaf268cb8fcffead94f3c7ca495e056a9b47acdb7"
                          "51fb73e666c6c655ade8297297d07ad1ba5e43f1bca32301651339e22904cc8c42f58c30c04aafdb038dda0847dd988d"
                          "cda6f3bfd15c4b4c4525004aa06eeff8ca61783aacec57fb3d1f92b0fe2fd1a85f6724517b65e614ad6808d6f6ee34df"
                          "f7310fdc82aebfd904b01e1dc54b2927094b2db68d6f903b68401adebf5a7e08d78ff4ef5d63653a65040cf9bfd4aca7"
                          "984a74d37145986780fc0b16ac451649de6188a7dbdf191f64b5fc5e2ab47b57f7f7276cd419c17a3ca8e1b939ae49e4"
                          "88acba6b965610b5480109c8b17b80e1b7b750dfc7598d5d5011fd2dcc5600a32ef5b52a1ecc820e308aa342721aac09"
                          "43bf6686b64b2579376504ccc493d97e6aed3fb0f9cd71a43dd497f01f17c0e2cb3797aa2a2f256656168e6c496afc5f"
                          "b93246f6b1116398a346f1a641f3b041e989f7914f90cc2c7fff357876e506b50d334ba77c225bc307ba537152f3f161"
                          "0e4eafe595f6d9d90d11faa933a15ef1369546868a7f3a45a96768d40fd9d03412c091c6315cf4fde7cb68606937380d"
                          "b2eaaa707b4c4185c32eddcdd306705e4dc1ffc872eeee475a64dfac86aba41c0618983f8741c5ef68d3a101e8a3b8ca"
                          "c60c905c15fc910840b94c00a0b9d0",
               .signature = "0aab4c900501b3e24d7cdf4663326a3a87df5e4843b2cbdb67cbf6e460fec350aa5371b1508f9f4528ecea23c436d94b"
                            "5e8fcd4f681e30a6ac00a9704a188a03"},
        Vector{.name = "TEST SHA(abc)",
               .seed = "833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96dca3d42",
               .public_key = "ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
               .message = "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd"
                          "454d4423643ce80e2a9ac94fa54ca49f",
               .signature = "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b58909351fc9ac90b3ecfdfbc7c66431e030"
                            "3dca179c138ac17ad9bef1177331a704"},
    };
    return vectors;
}

std::vector<std::byte> bytes_of(std::string_view hex)
{
    return from_hex(hex).value_or(std::vector<std::byte>{});
}

template<std::size_t N>
std::array<std::byte, N> array_of(std::string_view hex)
{
    std::array<std::byte, N> out{};
    const std::vector<std::byte> bytes = bytes_of(hex);
    std::copy_n(bytes.begin(), std::min(bytes.size(), N), out.begin());
    return out;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests SHA512, the Ed25519 functions and from_hex().
 */
class TestBaseEd25519
{
public:
    void sha512HashesTheStandardVectors();
    void sha512PadsEveryBoundaryAndSplit();
    void signsAndVerifiesTheRfcVectors();
    void refusesTamperedSignatures();
    void roundTripsRandomKeys();
    void parsesHex();
};

//=============================================================================================================

void TestBaseEd25519::sha512HashesTheStandardVectors()
{
    const auto hash = [](std::string_view text) {
        return to_hex(SHA512().update(text).digest());
    };
    MNE_COMPARE(hash(""), std::string("cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e"));
    MNE_COMPARE(hash("abc"), std::string("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"));
    MNE_COMPARE(hash("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), std::string("204a8fc6dda82f0a0ced7beb8e08a41657c16ef468b228a8279be331a703c33596fd15c13b1b07f9aa1d3bea57789ca031ad85c7a71dd70354ec631238ca3445"));
    MNE_COMPARE(hash("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu"),
                std::string("8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909"));
    MNE_COMPARE(hash(std::string(1'000'000, 'a')), std::string("e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973ebde0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b"));
}

//=============================================================================================================

void TestBaseEd25519::sha512PadsEveryBoundaryAndSplit()
{
    // Python: hashlib.sha512(bytes(((i * 167) + (i >> 3)) & 0xff for i in range(n))).hexdigest()
    const std::vector<std::pair<std::size_t, std::string>> expected{
        {0, "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e"},
        {1, "b8244d028981d693af7b456af8efa4cad63d282e19ff14942c246e50d9351d22704a802a71c3580b6370de4ceb293c324a8423342557d4e5c38438f0e36910ee"},
        {111, "61c79dd024f8a8279754be22d007f38c3e9b088783b6ac6f2b85ccd4e6ad4a601b128017a5e301ad012c880a6c129681071ad0104d1a0c59b8f361a9c5ba3116"},
        {112, "24e4acacf79768e97463588d1c66efaffe1e7d8c9ed6d0e271ad9c7b0cb1f8667d71f12d12c5d19d7e2de92a9b1cb1a8ba679c8e65ab639c22e63096cdb8cdf4"},
        {113, "278feb95cf7eed7f433efbbfd9e7d12cc7fc1a594dd97d6151f4ba8ba982948362f27ba4cd38f7cb31de566afc19bde2a866175790220829b9190176a659183b"},
        {127, "cdf5194296cb1f9b36feb3ee13c6027fecb4977527f9fd5bcdb7d4507c30a3d8129e31c46fed0196a55392d061690f346cde9d843fa9b3494639f3b4fc276665"},
        {128, "60184c3736491ab4b66b023510d099759806ded77998ddfd9c1a179fed2995a0c04542455990aa4de352b7db1d15b95af0b393910fcec12bd5eefa5ac3c835b6"},
        {129, "1ea6e2c1df2348deb60cd59da331ebfff04ade7b240f52b6ade9faf5af8f9fcfe456ea822d332a8463d6cccd98995983ae8b2290789f8bb0f1c7343e97706bf1"},
        {239, "a5d0beaf6d9de1a12dc6c6198d54ef8e447c7b5adbcead021b72508848d2400ab0edf08678dd57bdf20817125cd87d042c1afa685fc7d5ae19dfd82f0bd28d13"},
        {240, "46ee12cc6cd3af7562ff180839a2d202461318678dc922c86525d0885cc0b819bc72649d962af0d79f2dda06a4530b16f4a8172aeb816b1479cf70f748dd863e"},
        {241, "5da5824c6554afc4b6bf43703617d2fea5f6b049cdae27054f167575e13ea40fa47216da073049012ebb6cc0d22fba190082c4b37a126db59c9c6c663791d01c"},
        {255, "9b7f320574b991f629173182ba91a66ccbd75f29dd27d116dbe9cf4e509103da161ec2c69664e3084348ea0cbb333342f1c0173e7aa129fcd58b14aa4a83d700"},
        {256, "11a4021efd9ea7290dd745b14869fb3378076fc8c62137f539ef60700bd9bef45a6b0174f82656930172bffc3604e7554fd55c4d0d20e07684600c81f9e0eefe"},
        {300, "709c5a0e14b6b86fad1da789e8aff18796a7f3e76e6c82cb72490acecc04b96854beafe636f87216f9d8a7dcc11fe59b6738cd1d03b4d62c30b0713fb642d265"},
    };
    std::vector<std::byte> data(300);
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<std::byte>((i * 167) + (i >> 3));
    }
    const std::span<const std::byte> all(data);
    for (const auto& [n, digest] : expected) {
        const std::span<const std::byte> part = all.first(n);
        MNE_COMPARE(to_hex(SHA512::hash(part)), digest);
        const std::size_t cut = n / 3;
        SHA512 sha;
        sha.update(part.first(cut)).update(part.subspan(cut));
        MNE_COMPARE(to_hex(sha.digest()), digest);
    }
}

//=============================================================================================================

void TestBaseEd25519::signsAndVerifiesTheRfcVectors()
{
    for (const Vector& vector : rfc8032_vectors()) {
        const Ed25519Seed seed = array_of<32>(vector.seed);
        const std::vector<std::byte> message = bytes_of(vector.message);
        const Ed25519PublicKey key = ed25519_public_key(seed);
        MNE_COMPARE(to_hex(key), std::string(vector.public_key));
        const Ed25519Signature signature = ed25519_sign(seed, message);
        MNE_COMPARE(to_hex(signature), std::string(vector.signature));
        MNE_VERIFY2(ed25519_verify(key, message, signature), vector.name);
    }
}

//=============================================================================================================

void TestBaseEd25519::refusesTamperedSignatures()
{
    const Vector& vector = rfc8032_vectors()[2];
    const Ed25519PublicKey key = array_of<32>(vector.public_key);
    const std::vector<std::byte> message = bytes_of(vector.message);
    const Ed25519Signature signature = array_of<64>(vector.signature);
    MNE_VERIFY(ed25519_verify(key, message, signature));

    std::vector<std::byte> otherMessage = message;
    otherMessage[0] ^= std::byte{0x01};
    MNE_VERIFY(!ed25519_verify(key, otherMessage, signature));
    std::vector<std::byte> longer = message;
    longer.push_back(std::byte{0});
    MNE_VERIFY(!ed25519_verify(key, longer, signature));

    for (const std::size_t at : {std::size_t{0}, std::size_t{31}, std::size_t{32}, std::size_t{63}}) {
        Ed25519Signature bent = signature;
        bent[at] ^= std::byte{0x40};
        MNE_VERIFY(!ed25519_verify(key, message, bent));
    }

    // S + L is the same scalar mod L, but S >= L is refused (no malleability)
    Ed25519Signature malleable = signature;
    const std::array<unsigned, 32> order{0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                                         0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};
    unsigned carry = 0;
    for (std::size_t i = 0; i < 32; ++i) {
        const unsigned sum = std::to_integer<unsigned>(malleable[32 + i]) + order[i] + carry;
        malleable[32 + i] = static_cast<std::byte>(sum & 0xffU);
        carry = sum >> 8;
    }
    MNE_COMPARE(carry, 0U);
    MNE_VERIFY(!ed25519_verify(key, message, malleable));

    // Another vector's key, and a y that is no point of the curve (y = 2 has no x)
    MNE_VERIFY(!ed25519_verify(array_of<32>(rfc8032_vectors()[0].public_key), message, signature));
    Ed25519PublicKey offCurve{};
    offCurve[0] = std::byte{2};
    MNE_VERIFY(!ed25519_verify(offCurve, message, signature));
    // y = p is not canonical
    Ed25519PublicKey nonCanonical = array_of<32>("edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f");
    MNE_VERIFY(!ed25519_verify(nonCanonical, message, signature));
}

//=============================================================================================================

void TestBaseEd25519::roundTripsRandomKeys()
{
    std::mt19937_64 random(20261213);
    for (int round = 0; round < 8; ++round) {
        Ed25519Seed seed{};
        for (std::byte& b : seed) {
            b = static_cast<std::byte>(random() & 0xffU);
        }
        std::vector<std::byte> message(static_cast<std::size_t>(round) * 37);
        for (std::byte& b : message) {
            b = static_cast<std::byte>(random() & 0xffU);
        }
        const Ed25519PublicKey key = ed25519_public_key(seed);
        const Ed25519Signature signature = ed25519_sign(seed, message);
        MNE_VERIFY(ed25519_verify(key, message, signature));
        MNE_COMPARE(ed25519_sign(seed, message), signature);
        if (!message.empty()) {
            message.back() ^= std::byte{0x80};
            MNE_VERIFY(!ed25519_verify(key, message, signature));
        }
    }
}

//=============================================================================================================

void TestBaseEd25519::parsesHex()
{
    const std::vector<std::byte> bytes = from_hex("00ff7Fa0").value_or(std::vector<std::byte>{});
    MNE_COMPARE(bytes.size(), std::size_t{4});
    MNE_COMPARE(to_hex(bytes), std::string("00ff7fa0"));
    MNE_VERIFY(from_hex("").has_value() && from_hex("")->empty());
    MNE_VERIFY(!from_hex("abc").has_value());
    MNE_VERIFY(!from_hex("0g").has_value());
    MNE_VERIFY(!from_hex("g0").has_value());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestBaseEd25519, MNE_TEST(sha512HashesTheStandardVectors), MNE_TEST(sha512PadsEveryBoundaryAndSplit),
              MNE_TEST(signsAndVerifiesTheRfcVectors), MNE_TEST(refusesTamperedSignatures), MNE_TEST(roundTripsRandomKeys), MNE_TEST(parsesHex))
