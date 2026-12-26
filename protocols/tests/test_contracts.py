#!/usr/bin/env python3
"""Independent v1 layout checks; no original artifacts or game launch required."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT/'python'))
from mnm_protocols import frame_v1 as frame, input_v1 as inputs, media_v1 as media, render_control_v1 as control


class Contracts(unittest.TestCase):
    def test_render_ring_v3_identity(self):
        from mnm_protocols import render_commands_v2 as old, render_commands_v3 as new
        expected=b'MNMRDC03'+struct.pack('<II',3,1048640)+bytes(48)
        self.assertEqual(new.initial_header(),expected)
        self.assertTrue(new.valid_header(expected,1048640))
        self.assertFalse(old.valid_header(expected,1048640))
        self.assertFalse(new.valid_header(old.initial_header(),1048640))
        self.assertEqual((new.PUBLISHED_OFFSET,new.ACKNOWLEDGED_OFFSET,new.CAPACITY),(20,36,1048576))

    def test_render_control(self):
        expected=b'MNMRCV01'+struct.pack('<II',1,576)+bytes(48)
        self.assertEqual(control.initial_header(),expected)
        self.assertTrue(control.valid_header(expected,576))
        self.assertFalse(control.valid_header(expected,575))
        self.assertEqual([control.LAUNCH_ID_OFFSET,control.REQUEST_SEQUENCE_OFFSET,
                          control.TARGET_SESSION_OFFSET,control.RESPONSE_SEQUENCE_OFFSET,
                          control.CANCEL_OFFSET,control.PATH_LENGTH_OFFSET,control.ONLINE_OFFSET,
                          control.PATH_OFFSET,control.PATH_SIZE],[16,20,28,32,40,44,48,64,512])

    def test_generated_files_current(self):
        subprocess.run([sys.executable, '-B', str(ROOT/'generate.py'), '--check'], check=True)

    def test_literal_identity_and_rejection(self):
        # Literal independently specified legacy headers, not generated expectations.
        fixtures = [(frame, bytes.fromhex('4d4e4d474c3030310100000040000000'), 16777280),
                    (inputs, bytes.fromhex('4d4e4d494e4b30310100000040040000'), 1088),
                    (media, bytes.fromhex('4d4e4d4d454430310100000000080000'), 2048)]
        for module, prefix, size in fixtures:
            with self.subTest(module=module.__name__):
                expected = prefix + bytes(48)
                self.assertEqual(module.initial_header(), expected)
                self.assertTrue(module.valid_header(expected, size))
                self.assertFalse(module.valid_header(expected, size-1))
                self.assertFalse(module.valid_header(expected[:15], size))
                for offset in (0, 8, 12):
                    wrong = bytearray(expected)
                    wrong[offset] ^= 0xff
                    self.assertFalse(module.valid_header(wrong, size))

    def test_independent_field_layouts(self):
        # Each tuple is (name, byte offset, byte length), frozen from baseline docs.
        common = [('magic', 0, 8), ('version', 8, 4), ('declared_size', 12, 4)]
        layouts = [
            (frame, common + list(zip(
                ['sequence', 'width', 'height', 'stride', 'pixel_format', 'status',
                 'frame_count', 'create_hresult', 'create_count', 'enumeration_hresult',
                 'enumeration_count', 'enumeration_kind'], range(16, 64, 4), [4]*12))
             + [('pixels', 64, 16777216)]),
            (inputs, common + list(zip(
                ['sequence', 'active', 'cursor_x', 'cursor_y', 'width', 'height'],
                range(16, 40, 4), [4]*6)) + [('reserved', 40, 24), ('keys', 64, 1024)]),
            (media, common + [
                ('request_sequence',16,4), ('request_id',20,4), ('operation',24,4),
                ('flags',28,4), ('path_length',32,4), ('reserved_request_0',36,8),
                ('sound_cancel_generation',44,4), ('cancelled_request_id',48,4),
                ('reserved_request_1',52,12), ('path',64,260), ('reserved_request_2',324,188),
                ('response_id',512,4), ('response_status',516,4), ('heartbeat',520,4),
                ('accepted_id',524,4), ('response_sequence',528,4), ('reserved_response',532,1516)])]
        for module, layout in layouts:
            schema = json.loads((ROOT/'schemas'/f"{module.__name__.split('.')[-1].replace('_', '-')}.json").read_text())
            self.assertEqual([(f['name'],f['offset'],f['size']) for f in schema['fields']], layout)
            for name, offset, size in layout:
                self.assertEqual(getattr(module, name.upper()+'_OFFSET'), offset)
                self.assertEqual(getattr(module, name.upper()+'_SIZE'), size)

    def test_independent_values_and_payloads(self):
        self.assertEqual((frame.PIXEL_FORMAT_RGBA8888, frame.MAX_WIDTH, frame.MAX_HEIGHT), (1,2048,2048))
        statuses = ['NOT_LOADED','FRAME_PUBLISHED','LOCK_FAILED','SURFACE_REJECTED','DLL_LOADED',
                    'HOOK_ARMED','INSIDE_CREATE','INTERFACE_INTERCEPTED','CREATE_FAILED','HOOK_FAILED',
                    'INTERCEPTION_FAILED','ENUMERATING','ENUMERATION_COMPLETE','ENUMERATION_FAILED']
        self.assertEqual([getattr(frame,'STATUS_'+s) for s in statuses], list(range(14)))
        self.assertEqual((frame.ENUMERATION_KIND_ENUMERATE_A,frame.ENUMERATION_KIND_ENUMERATE_EX_A),(1,2))
        self.assertEqual((inputs.KEY_COUNT, inputs.KEY_DOWN_MASK, inputs.KEY_GENERATION_MASK),
                         (256,0x80000000,0x7fffffff))
        self.assertEqual((inputs.HEARTBEAT_MS,inputs.LEASE_MS),(50,500))
        self.assertEqual((media.OPERATION_MOVIE,media.OPERATION_FILE_SOUND,media.OPERATION_STOP_FILE_SOUND),(1,2,3))
        self.assertEqual([getattr(media,'STATUS_'+s) for s in
                          ['LOADING','ACCEPTED','COMPLETE','CANCELLED','DECODER_ERROR','UNSUPPORTED','SOUND_BUSY']],
                         [1,2,3,4,5,6,7])
        self.assertEqual((media.MAX_PATH_LENGTH,media.HEARTBEAT_MS,media.POLL_MS,
                          media.STALE_HOST_MS,media.ACCEPTANCE_TIMEOUT_MS,media.PLAYBACK_TIMEOUT_MS),
                         (259,25,5,5000,10000,600000))
        self.assertEqual((media.SOUND_FLAG_ASYNC,media.SOUND_FLAG_NO_DEFAULT,media.SOUND_FLAG_LOOP,
                          media.SOUND_FLAG_NO_STOP,media.SOUND_FLAG_FILENAME,media.SOUND_ALLOWED_FLAGS),
                         (1,2,8,16,0x20000,0x2001b))
        key_bytes = bytearray(1088)
        struct.pack_into('<I',key_bytes,inputs.KEYS_OFFSET+65*4,inputs.KEY_DOWN_MASK|1)
        self.assertEqual(key_bytes[324:328],b'\x01\x00\x00\x80')
        response = bytearray(2048)
        struct.pack_into('<II',response,media.RESPONSE_ID_OFFSET,7,media.STATUS_ACCEPTED)
        self.assertEqual(response[512:520],b'\x07\x00\x00\x00\x02\x00\x00\x00')

    def test_all_schemas_headers_and_cross_rejection(self):
        import importlib
        import generate as gen

        modules = []
        for schema_path in sorted((ROOT / 'schemas').glob('*.json')):
            schema = json.loads(schema_path.read_text())
            gen.validate(schema)
            stem = f"{schema['name']}_v{schema['version']}"
            mod = importlib.import_module(f'mnm_protocols.{stem}')
            modules.append((stem, schema, mod))

        self.assertGreaterEqual(len(modules), 12)
        for stem, schema, mod in modules:
            with self.subTest(schema=stem):
                hdr = mod.initial_header()
                self.assertEqual(len(hdr), schema['header_size'])
                self.assertTrue(mod.valid_header(hdr, schema['size']))
                self.assertFalse(mod.valid_header(hdr, schema['size'] - 1))
                self.assertFalse(mod.valid_header(hdr, schema['size'] + 1))
                self.assertFalse(mod.valid_header(hdr[:-1], schema['size']))
                for offset in (0, 7, 8, 12):
                    corrupted = bytearray(hdr)
                    corrupted[offset] ^= 0xff
                    self.assertFalse(mod.valid_header(corrupted, schema['size']))
                for f in schema['fields']:
                    self.assertEqual(getattr(mod, f"{f['name'].upper()}_OFFSET"), f['offset'])
                    self.assertEqual(getattr(mod, f"{f['name'].upper()}_SIZE"), f['size'])

        for stem_a, schema_a, mod_a in modules:
            hdr_a = mod_a.initial_header()
            for stem_b, schema_b, mod_b in modules:
                if stem_a == stem_b:
                    continue
                self.assertFalse(
                    mod_b.valid_header(hdr_a, schema_b['size']),
                    f'{stem_b} must reject {stem_a} header',
                )

    def test_generate_validate_negative_controls(self):
        import copy
        import generate as gen

        base = json.loads((ROOT / 'schemas' / 'render_control-v1.json').read_text())
        gen.validate(base)

        def mutate(fn):
            s = copy.deepcopy(base)
            fn(s)
            with self.assertRaises(AssertionError):
                gen.validate(s)

        mutate(lambda s: s.__setitem__('byte_order', 'big'))
        mutate(lambda s: s.__setitem__('magic', 'SHORT'))
        mutate(lambda s: s.__setitem__('declared_size_kind', 'other'))
        mutate(lambda s: s.__setitem__('header_size', s['size'] + 4))
        mutate(lambda s: s['fields'][1].__setitem__('offset', s['fields'][1]['offset'] + 4))
        mutate(lambda s: s['fields'][1].__setitem__('name', s['fields'][0]['name']))
        mutate(lambda s: s['fields'][1].__setitem__('owner', 'nobody'))
        mutate(lambda s: s['fields'][1].__setitem__('type', 'u64le'))
        mutate(lambda s: s['fields'][1].__setitem__('size', 8))
        mutate(lambda s: s.__setitem__('size', s['size'] + 4))

        # Constant/enum name collisions must fail constants().
        s_col = copy.deepcopy(base)
        s_col['constants']['version'] = 99
        with self.assertRaises(AssertionError):
            gen.constants(s_col)

    def test_published_light_reader_cpp_contract(self):
        import shutil
        import tempfile

        cxx = shutil.which('clang++') or shutil.which('g++')
        if not cxx:
            self.skipTest('No C++ compiler available')

        src = r'''
#include "mnm/published_light_reader.hpp"
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

static void expectThrow(auto fn) {
    bool threw = false;
    try { fn(); } catch (const std::exception&) { threw = true; }
    assert(threw);
}

int main(int argc, char** argv) {
    assert(argc == 2);
    const std::string dir = argv[1];
    const std::string goodPath = dir + "/light.bin";
    const std::string linkPath = dir + "/light.link";
    const std::string shortPath = dir + "/short.bin";
    const std::string badMagicPath = dir + "/badmagic.bin";
    const std::string badSizePath = dir + "/badsize.bin";

    // Missing file and directory rejections.
    expectThrow([&]{ mnm::protocol::PublishedLightReader r((dir + "/missing.bin").c_str()); });
    expectThrow([&]{ mnm::protocol::PublishedLightReader r(dir.c_str()); });

    // Truncated file rejection.
    {
        int fd = open(shortPath.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
        assert(fd >= 0);
        assert(ftruncate(fd, 64) == 0);
        close(fd);
        expectThrow([&]{ mnm::protocol::PublishedLightReader r(shortPath.c_str()); });
    }

    auto makeMapped = [](const std::string& path, const char* magic, std::uint32_t declaredSize) {
        int fd = open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0600);
        assert(fd >= 0);
        assert(ftruncate(fd, MNM_PL_BYTES) == 0);
        auto* p = static_cast<std::uint32_t*>(mmap(nullptr, MNM_PL_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
        close(fd);
        assert(p != MAP_FAILED);
        std::memset(p, 0, MNM_PL_BYTES);
        std::memcpy(p, magic, 8);
        p[MNM_PL_SIZE] = declaredSize;
        return p;
    };

    // Bad magic and bad declared size rejections.
    {
        auto* p = makeMapped(badMagicPath, "BADMAGIC", MNM_PL_BYTES);
        munmap(p, MNM_PL_BYTES);
        expectThrow([&]{ mnm::protocol::PublishedLightReader r(badMagicPath.c_str()); });
    }
    {
        auto* p = makeMapped(badSizePath, MNM_PL_MAGIC, MNM_PL_BYTES - 4);
        munmap(p, MNM_PL_BYTES);
        expectThrow([&]{ mnm::protocol::PublishedLightReader r(badSizePath.c_str()); });
    }

    // Valid mapping + symlink rejection + seqlock/bounds/bind checks.
    auto* writer = makeMapped(goodPath, MNM_PL_MAGIC, MNM_PL_BYTES);
    assert(symlink(goodPath.c_str(), linkPath.c_str()) == 0);
    expectThrow([&]{ mnm::protocol::PublishedLightReader r(linkPath.c_str()); });

    mnm::protocol::PublishedLightReader reader(goodPath.c_str());

    // Serial 0 -> empty latest, current(0) false.
    assert(!reader.current(0));
    assert(reader.latest().serial == 0);

    // Odd serial -> write in progress -> empty latest.
    __atomic_store_n(writer + MNM_PL_SERIAL, 1u, __ATOMIC_RELEASE);
    assert(!reader.current(1));
    assert(reader.latest().serial == 0);

    // Even serial with zero generation or OOB dims -> rejected.
    writer[MNM_PL_GENERATION] = 0;
    writer[MNM_PL_WIDTH] = 64;
    writer[MNM_PL_HEIGHT] = 64;
    writer[MNM_PL_LAYERS] = 4;
    __atomic_store_n(writer + MNM_PL_SERIAL, 2u, __ATOMIC_RELEASE);
    assert(reader.latest().serial == 0);

    writer[MNM_PL_GENERATION] = 7;
    writer[MNM_PL_WIDTH] = MNM_TH_MAX_XY + 1;
    __atomic_store_n(writer + MNM_PL_SERIAL, 4u, __ATOMIC_RELEASE);
    assert(reader.latest().serial == 0);

    writer[MNM_PL_WIDTH] = 64;
    writer[MNM_PL_HEIGHT] = MNM_TH_MAX_XY + 1;
    __atomic_store_n(writer + MNM_PL_SERIAL, 6u, __ATOMIC_RELEASE);
    assert(reader.latest().serial == 0);

    writer[MNM_PL_HEIGHT] = 64;
    writer[MNM_PL_LAYERS] = MNM_TH_MAX_Z + 1;
    __atomic_store_n(writer + MNM_PL_SERIAL, 8u, __ATOMIC_RELEASE);
    assert(reader.latest().serial == 0);

    // Valid publication + sample byte check + bind() checks.
    writer[MNM_PL_GENERATION] = 7;
    writer[MNM_PL_TICK] = 123;
    writer[MNM_PL_WIDTH] = 32;
    writer[MNM_PL_HEIGHT] = 24;
    writer[MNM_PL_LAYERS] = 3;
    reinterpret_cast<std::uint8_t*>(writer)[MNM_PL_HEADER] = 0x5Au;
    __atomic_store_n(writer + MNM_PL_SERIAL, 10u, __ATOMIC_RELEASE);

    const auto lat = reader.latest();
    assert(lat.serial == 10u && lat.generation == 7u && lat.width == 32u &&
           lat.height == 24u && lat.layers == 3u && lat.samples != nullptr);
    assert(lat.samples[0] == 0x5Au);
    assert(reader.current(10u));

    const auto* bound = reader.bind(10u, 7u, 123u, 32u, 24u, 3u);
    assert(bound == lat.samples);

    // Mismatched bind arguments must throw.
    expectThrow([&]{ (void)reader.bind(12u, 7u, 123u, 32u, 24u, 3u); });
    expectThrow([&]{ (void)reader.bind(10u, 8u, 123u, 32u, 24u, 3u); });
    expectThrow([&]{ (void)reader.bind(10u, 7u, 124u, 32u, 24u, 3u); });
    expectThrow([&]{ (void)reader.bind(10u, 7u, 123u, 33u, 24u, 3u); });
    expectThrow([&]{ (void)reader.bind(10u, 7u, 123u, 32u, 25u, 3u); });
    expectThrow([&]{ (void)reader.bind(10u, 7u, 123u, 32u, 24u, 4u); });
    expectThrow([&]{ (void)reader.bind(10u, 0u, 123u, 32u, 24u, 3u); });

    // Serial advancing invalidates prior snapshot.
    __atomic_store_n(writer + MNM_PL_SERIAL, 11u, __ATOMIC_RELEASE);
    assert(!reader.current(10u));
    expectThrow([&]{ (void)reader.bind(10u, 7u, 123u, 32u, 24u, 3u); });

    munmap(writer, MNM_PL_BYTES);
    return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix='mnm_pl_test_') as td:
            td_path = Path(td)
            cpp_path = td_path / 'pl_test.cpp'
            bin_path = td_path / 'pl_test'
            cpp_path.write_text(src)
            cmd = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                   '-I', str(ROOT / 'include'), str(cpp_path), '-o', str(bin_path)]
            subprocess.run(cmd, check=True)
            subprocess.run([str(bin_path), str(td_path)], check=True)


if __name__ == '__main__':
    unittest.main()
