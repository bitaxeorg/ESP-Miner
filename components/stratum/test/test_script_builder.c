#include "unity.h"
#include "script_builder.h"
#include <string.h>

TEST_CASE("address_to_scriptpubkey P2PKH mainnet", "[script_builder]")
{
    uint8_t script[MAX_SCRIPTPUBKEY_LEN];
    size_t script_len = 0;
    int res = address_to_scriptpubkey("1DYwPTnC4NgEmoqbLbcRqoSzVeH3ehmGbV", script, &script_len);
    TEST_ASSERT_EQUAL(0, res);
    TEST_ASSERT_EQUAL(25, script_len);
    TEST_ASSERT_EQUAL(0x76, script[0]); // OP_DUP
    TEST_ASSERT_EQUAL(0xa9, script[1]); // OP_HASH160
    TEST_ASSERT_EQUAL(0x14, script[2]); // PUSH20
    TEST_ASSERT_EQUAL(0x89, script[3]); // first byte of hash
    TEST_ASSERT_EQUAL(0x88, script[23]); // OP_EQUALVERIFY
    TEST_ASSERT_EQUAL(0xac, script[24]); // OP_CHECKSIG
}

TEST_CASE("address_to_scriptpubkey P2SH mainnet", "[script_builder]")
{
    uint8_t script[MAX_SCRIPTPUBKEY_LEN];
    size_t script_len = 0;
    int res = address_to_scriptpubkey("33MGnVL6rnKqt6Jjt3HbRqWJrhwy65dMhS", script, &script_len);
    TEST_ASSERT_EQUAL(0, res);
    TEST_ASSERT_EQUAL(23, script_len);
    TEST_ASSERT_EQUAL(0xa9, script[0]); // OP_HASH160
    TEST_ASSERT_EQUAL(0x14, script[1]); // PUSH20
    TEST_ASSERT_EQUAL(0x12, script[2]); // first byte of hash
    TEST_ASSERT_EQUAL(0x87, script[22]); // OP_EQUAL
}

TEST_CASE("address_to_scriptpubkey P2WPKH mainnet", "[script_builder]")
{
    uint8_t script[MAX_SCRIPTPUBKEY_LEN];
    size_t script_len = 0;
    int res = address_to_scriptpubkey("bc1q42aueh0wluqpzg3ng32kvaugnx4thnxa7y625x", script, &script_len);
    TEST_ASSERT_EQUAL(0, res);
    TEST_ASSERT_EQUAL(22, script_len);
    TEST_ASSERT_EQUAL(0x00, script[0]); // OP_0
    TEST_ASSERT_EQUAL(0x14, script[1]); // PUSH20
    TEST_ASSERT_EQUAL(0xaa, script[2]);
    TEST_ASSERT_EQUAL(0xdd, script[21]);
}

TEST_CASE("address_to_scriptpubkey P2WSH mainnet", "[script_builder]")
{
    uint8_t script[MAX_SCRIPTPUBKEY_LEN];
    size_t script_len = 0;
    int res = address_to_scriptpubkey("bc1qqypqxpq9qcrsszg2pvxq6rs0zqg3yyc5z5tpwxqergd3c8g7rusqyp0mu0", script, &script_len);
    TEST_ASSERT_EQUAL(0, res);
    TEST_ASSERT_EQUAL(34, script_len);
    TEST_ASSERT_EQUAL(0x00, script[0]); // OP_0
    TEST_ASSERT_EQUAL(0x20, script[1]); // PUSH32
    TEST_ASSERT_EQUAL(0x01, script[2]);
    TEST_ASSERT_EQUAL(0x20, script[33]);
}

TEST_CASE("address_to_scriptpubkey P2TR mainnet", "[script_builder]")
{
    uint8_t script[MAX_SCRIPTPUBKEY_LEN];
    size_t script_len = 0;
    int res = address_to_scriptpubkey("bc1pllhdmn9m42vcsamx24zrxgs3qrl7ahwvhw4fnzrhve25gvezzyqqc0cgpt", script, &script_len);
    TEST_ASSERT_EQUAL(0, res);
    TEST_ASSERT_EQUAL(34, script_len);
    TEST_ASSERT_EQUAL(0x51, script[0]); // OP_1
    TEST_ASSERT_EQUAL(0x20, script[1]); // PUSH32
    TEST_ASSERT_EQUAL(0xff, script[2]);
    TEST_ASSERT_EQUAL(0x00, script[33]);
}

TEST_CASE("address_to_scriptpubkey invalid address returns -1", "[script_builder]")
{
    uint8_t script[MAX_SCRIPTPUBKEY_LEN];
    size_t script_len = 0;
    TEST_ASSERT_EQUAL(-1, address_to_scriptpubkey("invalid_address", script, &script_len));
    TEST_ASSERT_EQUAL(-1, address_to_scriptpubkey("bc1invalidbech32address", script, &script_len));
    TEST_ASSERT_EQUAL(-1, address_to_scriptpubkey("", script, &script_len));
    TEST_ASSERT_EQUAL(-1, address_to_scriptpubkey(NULL, script, &script_len));
}

TEST_CASE("build_coinbase_output serialization", "[script_builder]")
{
    uint8_t script[] = { 0x00, 0x14, 0x01, 0x02, 0x03, 0x04 };
    uint8_t out[MAX_COINBASE_OUTPUT_LEN];
    uint64_t sats = 312500000ULL;
    size_t written = build_coinbase_output(out, sizeof(out), sats, script, sizeof(script));
    TEST_ASSERT_EQUAL(9 + sizeof(script), written);

    TEST_ASSERT_EQUAL_HEX8(0x20, out[0]);
    TEST_ASSERT_EQUAL_HEX8(0x5f, out[1]);
    TEST_ASSERT_EQUAL_HEX8(0xa0, out[2]);
    TEST_ASSERT_EQUAL_HEX8(0x12, out[3]);
    TEST_ASSERT_EQUAL_HEX8(0x00, out[4]);
    TEST_ASSERT_EQUAL_HEX8(0x00, out[5]);
    TEST_ASSERT_EQUAL_HEX8(0x00, out[6]);
    TEST_ASSERT_EQUAL_HEX8(0x00, out[7]);

    TEST_ASSERT_EQUAL(sizeof(script), out[8]);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(script, out + 9, sizeof(script));
}

TEST_CASE("build_op_return_output serialization", "[script_builder]")
{
    uint8_t data[] = "Bitaxe";
    uint8_t out[MAX_COINBASE_OUTPUT_LEN];
    size_t written = build_op_return_output(out, sizeof(out), data, 6);
    TEST_ASSERT_EQUAL(9 + 2 + 6, written);

    for (int i = 0; i < 8; i++) {
        TEST_ASSERT_EQUAL_HEX8(0x00, out[i]);
    }
    TEST_ASSERT_EQUAL(8, out[8]);
    TEST_ASSERT_EQUAL_HEX8(0x6a, out[9]);
    TEST_ASSERT_EQUAL_HEX8(0x06, out[10]);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(data, out + 11, 6);
}
