// test_data_binary.cpp created on 2020-06-20 as part of xcikit project
// https://github.com/rbrich/xcikit
//
// Copyright 2020-2026 Radek Brich
// Licensed under the Apache License, Version 2.0 (see LICENSE file)

#include <catch2/catch_test_macros.hpp>

#include <xci/data/BinaryWriter.h>
#include <xci/data/BinaryReader.h>

#include <bit>
#include <string>
#include <sstream>
#include <optional>

using namespace xci::data;


static constexpr auto archive_header = std::endian::native == std::endian::little
        ? "\xCB\xDF\x30\x01" : "\xCB\xDF\x30\x02";


struct Record {
    int32_t id = 100;
    bool flag = false;

    template <class Archive>
    void serialize(Archive& ar) {
        ar(id)(flag);
    }
};


struct MasterRecord {
    Record rec1 { 1, false };
    Record rec2 { 2, true };

    template <class Archive>
    void serialize(Archive& ar) {
        ar(rec1)(rec2);
    }
};


struct OptionalRecord {
    std::optional<int32_t> value;

    template <class Archive>
    void serialize(Archive& ar) {
        ar(value);
    }
};


TEST_CASE( "Chained calls on temporary binary archives", "[data]" )
{
    std::stringstream buf;
    Record input{42, true};
    Record output;

    SECTION( "Automatic keys" ) {
        BinaryWriter{buf}(input.id)(input.flag);
        BinaryReader{buf}(output.id)(output.flag).finish_and_check();
    }

    SECTION( "Explicit key and name" ) {
        // Call the three-argument overload before chaining turns the archive into an lvalue.
        BinaryWriter{buf}(0, "id", input.id)(input.flag);
        BinaryReader{buf}(0, "id", output.id)(output.flag).finish_and_check();
    }

    CHECK(output.id == input.id);
    CHECK(output.flag == input.flag);
}


TEST_CASE( "BinaryWriter", "[data]" )
{
    std::stringstream buf("");

    std::string expected = archive_header;

    SECTION( "empty archive" ) {
        expected.append(1, '\x00');  // SIZE=0
        {
            BinaryWriter writer(buf);
        }
        CHECK(buf.str() == expected);
    }

    SECTION( "POD values" ) {
        expected.append(1, '\x12');  // SIZE=18 (5+9+1+1+2)

        uint32_t x = 123;
        static_assert(BinaryBase::to_chunk_type<decltype(x)>() == BinaryBase::Type::Fixed32);
        expected.append(1, '\x50');  // TYPE=5, KEY=0
        expected.append((char*)&x, 4);

        double f = 3.14;
        static_assert(BinaryBase::to_chunk_type<decltype(f)>() == BinaryBase::Type::Float64);
        expected.append(1, '\x91');  // TYPE=9, KEY=1
        expected.append((char*)&f, 8);

        bool b = true;
        expected.append(1, '\x22');  // TYPE=2, KEY=2

        // nullptr
        int* n = nullptr;
        expected.append(1, '\x03');  // TYPE=0, KEY=3

        std::byte z {42};
        expected.append(1, '\x34');  // TYPE=3, KEY=4
        expected.append((char*)&z, 1);

        {
            BinaryWriter writer(buf);
            writer(x)(f)(b)(n)(z);
        }
        CHECK(buf.str() == expected);
    }

    SECTION( "Record" ) {
        Record rec;

        // content size
        expected.append(1, '\x08');  // SIZE=8 (6 + 2)

        // group start
        expected.append("\xE0\x06");  // TYPE=14, KEY=0; LEN=6

        // int32_t id
        static_assert(BinaryBase::to_chunk_type<decltype(rec.id)>() == BinaryBase::Type::Fixed32);
        expected.append(1, '\x50');  // TYPE=5, KEY=0
        expected.append((char*)&rec.id, 4);

        // bool flag
        expected.append(1, '\x11');  // TYPE=1, KEY=1

        {
            BinaryWriter writer(buf);
            writer(rec);
        }
        CHECK(buf.str() == expected);
    }

    SECTION( "MasterRecord + CRC-32" ) {
        MasterRecord rec;

        // add CRC32 to flags
        expected.back() |= 4;

        // content size
        expected.append(1, '\x18');  // SIZE=18 (16 + 2 + 6)

        // MasterRecord: group start
        expected.append("\xE0\x10");  // TYPE=14, KEY=0; LEN=16 (2*8)

        // rec1
        expected.append("\xE0\x06\x50");
        expected.append((char*)&rec.rec1.id, 4);
        expected.append("\x11");

        // rec2
        expected.append("\xE1\x06\x50");
        expected.append((char*)&rec.rec2.id, 4);
        expected.append("\x21");  // NOLINT

        // Control: metadata (expecting CRC32)
        expected.append("\xF0");

        {
            BinaryWriter writer(buf, true);
            writer(rec);
        }

        Crc32 crc;
        expected.append(1, '\x51');
        crc.feed(expected.data(), expected.size());
        expected.append((char*)&crc, sizeof(crc));

        CHECK(buf.str() == expected);
    }
}


TEST_CASE( "BinaryReader requires native byte order", "[data]" )
{
    for (char flags = 0; flags <= 3; ++flags) {
        CAPTURE(flags);
        std::string input = archive_header;
        input.back() = flags;
        input.push_back('\0');  // empty archive
        std::istringstream buf(input);
        if (flags == archive_header[3]) {  // native endianness flag
            CHECK_NOTHROW(BinaryReader{buf}.finish_and_check());
        } else {  // non-native endianness flag or invalid
            CHECK_THROWS_AS(BinaryReader{buf}, ArchiveBadFlags);
        }
    }
}


TEST_CASE( "BinaryReader", "[data]" )
{
    std::stringstream buf("");

    std::string input = archive_header;

    SECTION( "empty archive" ) {
        input.append(1, '\x00');  // SIZE=0
        buf.str(input);

        uint32_t x = 123;
        try {
            BinaryReader reader(buf);
            reader(x);
            reader.finish_and_check();
        } catch (const ArchiveError& e) {
            INFO(e.what());
            FAIL();
        }
        CHECK(x == 123);  // not changed
        CHECK(buf);
    }

    SECTION( "POD values" ) {
        // feed input
        input.append(1, '\x12');  // SIZE=18 (5+9+1+1+2)

        uint32_t in_x = 123;
        static_assert(BinaryBase::to_chunk_type<decltype(in_x)>() == BinaryBase::Type::Fixed32);
        input.append(1, '\x50');  // TYPE=5, KEY=0
        input.append((char*)&in_x, 4);

        double in_f = 3.14;
        static_assert(BinaryBase::to_chunk_type<decltype(in_f)>() == BinaryBase::Type::Float64);
        input.append(1, '\x91');  // TYPE=9, KEY=1
        input.append((char*)&in_f, 8);

        input.append(1, '\x22');  // TYPE=2 (true), KEY=2
        input.append(1, '\x03');  // TYPE=0 (null), KEY=3

        std::byte in_z {42};
        static_assert(BinaryBase::to_chunk_type<decltype(in_z)>() == BinaryBase::Type::Fixed8);
        input.append(1, '\x34');  // TYPE=3, KEY=4
        input.append((char*)&in_z, 1);
        buf.str(input);

        // read values from input
        uint32_t x = 0;
        double f = 0.0;
        bool b = false;
        std::unique_ptr<int> n;
        std::byte z {0};
        try {
            BinaryReader reader(buf);
            reader(x)(f)(b)(n)(z);
            reader.finish_and_check();
        } catch (const ArchiveError& e) {
            INFO(e.what());
            FAIL();
        }
        CHECK(x == in_x);
        CHECK(f == in_f);
        CHECK(b);
        CHECK(z == in_z);
        CHECK(buf);
    }

    SECTION( "Record" ) {
        Record rec = {91, true};

        // feed input
        static_assert(BinaryBase::to_chunk_type<decltype(rec.id)>() == BinaryBase::Type::Fixed32);
        input.append("\x08\xE0\x06\x50", 4);  // SIZE=8, group 0 start, LEN=6, chunk Fixed32/0
        input.append((char*)&rec.id, 4);
        input.append(1, '\x21');  // flag = true
        buf.str(input);

        // read record from input
        rec = {0, false};
        try {
            BinaryReader reader(buf);
            reader(rec);
            reader.finish_and_check();
        } catch (const ArchiveError& e) {
            INFO(e.what());
            FAIL();
        }
        CHECK(rec.id == 91);
        CHECK(rec.flag);
        CHECK(buf);
    }

    SECTION( "MasterRecord + CRC-32" ) {
        int32_t id1 = 111;
        int32_t id2 = -222;

        // add CRC32 to flags
        input.back() |= 4;

        // content size
        input.append(1, '\x18');  // SIZE=18 (16 + 2 + 6)

        // MasterRecord: group start
        input.append("\xE0\x10");  // TYPE=14, KEY=0; LEN=16 (2*8)

        // rec1
        input.append("\xE0\x06\x50", 3);
        input.append((char*)&id1, 4);
        input.append("\x11");  // flag = false

        // rec2
        input.append("\xE1\x06\x50", 3);
        input.append((char*)&id2, 4);
        input.append("\x21");  // NOLINT; flag = true

        // Control: metadata, CRC32 head
        input.append("\xF0\x51", 2);

        Crc32 crc;
        crc.feed(input.data(), input.size());
        input.append((char*)&crc, sizeof(crc));

        buf.str(input);

        // read record from input
        MasterRecord rec;
        try {
            BinaryReader reader(buf);
            reader(rec);
            reader.finish_and_check();
        } catch (const ArchiveError& e) {
            INFO(e.what());
            FAIL();
        }
        CHECK(rec.rec1.id == id1);
        CHECK(!rec.rec1.flag);
        CHECK(rec.rec2.id == id2);
        CHECK(rec.rec2.flag);

        CHECK(buf);
    }
}


TEST_CASE( "BinaryReader: absent optional clears value", "[data]" )
{
    std::stringstream buf;
    {
        BinaryWriter writer(buf);
        writer(OptionalRecord{});
    }

    OptionalRecord loaded{42};
    {
        BinaryReader reader(buf);
        reader(loaded);
        reader.finish_and_check();
    }
    CHECK_FALSE(loaded.value);
}


TEST_CASE( "Binary chunk type diagnostics", "[data]" )
{
    const ArchiveBadChunkType error(BinaryBase::Type::String, BinaryBase::Type::Master);
    CHECK(std::string(error.what()) == "Bad chunk type: expected String, got Master");

    const ArchiveBadChunkType not_found_error("Bool", BinaryBase::Type::ChunkNotFound);
    CHECK(std::string(not_found_error.what()) == "Bad chunk type: expected Bool, got ChunkNotFound");
}
