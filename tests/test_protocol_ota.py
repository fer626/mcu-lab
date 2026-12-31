"""Tests puros del protocolo OTA v2 (main/protocol_ota.c) sin ESP-IDF ni hardware.

Compila la unidad C con cc y la carga por ctypes; los oráculos (CRC32, SHA-256 y
vectores dorados) viven en stdlib y en tests/vectors/ota_golden.json.
"""
import ctypes
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import unittest
import zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SRC = os.path.join(ROOT, "main", "protocol_ota.c")
VECTORS = os.path.join(ROOT, "tests", "vectors", "ota_golden.json")

HDR_LEN = 32
META_LEN = 52
NONCE_LEN = 12
TAG_LEN = 16
CHUNK_PAYLOAD = 160

ST_IDLE, ST_RECEIVING, ST_COMMITTING, ST_BOOT_TEST = range(4)
ST_OK, ST_BAD_SESSION, ST_BAD_OFFSET, ST_BAD_CRC, ST_BAD_TARGET, ST_BAD_SHA256, \
    ST_TOO_LARGE, ST_BUSY, ST_ROLLBACK, ST_NO_PARTITION = range(10)
T_BEGIN, T_CHUNK, T_END, T_ACK, T_NACK = 3, 4, 5, 6, 7
ROLE_TINACO_BIT = 1 << 1


class Hdr(ctypes.Structure):
    _pack_ = 1
    _fields_ = [
        ("magic", ctypes.c_uint8), ("type", ctypes.c_uint8),
        ("proto_ver", ctypes.c_uint8), ("flags", ctypes.c_uint8),
        ("session_id", ctypes.c_uint8 * 8),
        ("seq", ctypes.c_uint32), ("target_ids", ctypes.c_uint32),
        ("offset", ctypes.c_uint32), ("len", ctypes.c_uint16),
        ("crc32", ctypes.c_uint32), ("status", ctypes.c_uint8),
        ("reserved", ctypes.c_uint8),
    ]


class Meta(ctypes.Structure):
    _fields_ = [
        ("total_len", ctypes.c_uint32),
        ("sha256", ctypes.c_uint8 * 32),
        ("fw_version", ctypes.c_char * 16),
    ]


class RxState(ctypes.Structure):
    _fields_ = [
        ("state", ctypes.c_int),
        ("session_id", ctypes.c_uint8 * 8),
        ("total_len", ctypes.c_uint32), ("offset", ctypes.c_uint32),
        ("last_seq", ctypes.c_uint32),
        ("sha256", ctypes.c_uint8 * 32),
        ("fw_version", ctypes.c_char * 16),
    ]


class ShaCtx(ctypes.Structure):
    _fields_ = [
        ("state", ctypes.c_uint32 * 8),
        ("bitlen", ctypes.c_uint64),
        ("buf", ctypes.c_uint8 * 64),
        ("buflen", ctypes.c_size_t),
    ]


class ProtocolOTATests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(VECTORS, encoding="utf-8") as f:
            cls.v = json.load(f)
        cls.app = bytes((i * 37 + 11) & 0xFF for i in range(cls.v["app_len"]))
        cls.tmp = tempfile.mkdtemp(prefix="ota-proto-")
        lib = os.path.join(cls.tmp, "libprotocol_ota.so")
        subprocess.run(
            ["cc", "-shared", "-fPIC", "-std=c11", "-Wall", "-Wextra", "-Werror",
             SRC, "-o", lib],
            check=True, capture_output=True, text=True,
        )
        c = ctypes.CDLL(lib)
        cls.c = c
        c.ota_crc32.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_uint32)]
        c.ota_sha256_init.argtypes = [ctypes.POINTER(ShaCtx)]
        c.ota_sha256_update.argtypes = [ctypes.POINTER(ShaCtx), ctypes.c_char_p, ctypes.c_size_t]
        c.ota_sha256_final.argtypes = [ctypes.POINTER(ShaCtx), ctypes.c_char_p]
        c.ota_sha256.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p]
        c.ota_session_from_meta.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p]
        c.ota_hdr_encode.argtypes = [ctypes.POINTER(Hdr), ctypes.c_char_p]
        c.ota_hdr_decode.argtypes = [ctypes.c_char_p, ctypes.POINTER(Hdr)]
        c.ota_hdr_decode.restype = ctypes.c_int
        c.ota_frame_size.argtypes = [ctypes.c_uint16]
        c.ota_frame_size.restype = ctypes.c_size_t
        c.ota_meta_encode.argtypes = [ctypes.POINTER(Meta), ctypes.c_char_p]
        c.ota_meta_decode.argtypes = [ctypes.c_char_p, ctypes.POINTER(Meta)]
        c.ota_meta_decode.restype = ctypes.c_int
        c.ota_rx_state_init.argtypes = [ctypes.POINTER(RxState)]
        for fn in (c.ota_receiver_begin, c.ota_receiver_chunk, c.ota_receiver_end):
            fn.restype = ctypes.c_int
        c.ota_receiver_begin.argtypes = [ctypes.POINTER(RxState), ctypes.POINTER(Hdr),
                                         ctypes.POINTER(Meta), ctypes.c_uint8,
                                         ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint8),
                                         ctypes.POINTER(ctypes.c_uint32)]
        c.ota_receiver_chunk.argtypes = [ctypes.POINTER(RxState), ctypes.POINTER(Hdr),
                                         ctypes.c_char_p, ctypes.POINTER(ctypes.c_uint32),
                                         ctypes.POINTER(ctypes.c_uint8)]
        c.ota_receiver_end.argtypes = [ctypes.POINTER(RxState), ctypes.POINTER(Hdr),
                                       ctypes.POINTER(Meta), ctypes.c_char_p,
                                       ctypes.POINTER(ctypes.c_uint8)]

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def _crc(self, data):
        out = ctypes.c_uint32()
        self.c.ota_crc32(data, len(data), ctypes.byref(out))
        return out.value

    def _sha(self, data):
        out = ctypes.create_string_buffer(32)
        self.c.ota_sha256(data, len(data), out)
        return out.raw

    def _meta(self):
        m = Meta()
        m.total_len = self.v["app_len"]
        m.sha256 = (ctypes.c_ubyte * 32)(*bytes.fromhex(self.v["app_sha256"]))
        m.fw_version = self.v["fw_version"].encode()
        return m

    def _hdr(self, t, seq, offset, length, crc, status=0, targets=ROLE_TINACO_BIT,
             sid=None, proto_ver=2, magic=ord("N"), flags=1):
        h = Hdr()
        h.magic, h.type, h.proto_ver, h.flags = magic, t, proto_ver, flags
        raw_sid = sid if sid is not None else bytes.fromhex(self.v["session_id"])
        h.session_id = (ctypes.c_ubyte * 8)(*raw_sid)
        h.seq, h.target_ids, h.offset = seq, targets, offset
        h.len, h.crc32, h.status, h.reserved = length, crc, status, 0
        return h

    def _hdr_bytes(self, h):
        out = ctypes.create_string_buffer(HDR_LEN)
        self.c.ota_hdr_encode(ctypes.byref(h), out)
        return out.raw

    def _begin(self, st, seq=1, **kw):
        meta = self._meta()
        mb = self._meta_bytes(meta)
        h = self._hdr(T_BEGIN, seq, 0, META_LEN, self._crc(mb), **kw)
        status, off = ctypes.c_uint8(255), ctypes.c_uint32(999999)
        rc = self.c.ota_receiver_begin(ctypes.byref(st), ctypes.byref(h),
                                       ctypes.byref(meta), ROLE_TINACO_BIT,
                                       0x1E0000, ctypes.byref(status), ctypes.byref(off))
        return rc, status.value, off.value

    def _meta_bytes(self, m):
        out = ctypes.create_string_buffer(META_LEN)
        self.c.ota_meta_encode(ctypes.byref(m), out)
        return out.raw

    def _chunk(self, st, idx, seq=None, offset=None, crc=None, data=None):
        c = self.v["chunks"][idx]
        payload = data if data is not None else self.app[c["offset"]:c["offset"] + c["len"]]
        h = self._hdr(T_CHUNK, seq if seq is not None else 10 + idx,
                      c["offset"] if offset is None else offset, len(payload),
                      self._crc(payload) if crc is None else crc)
        st_off, status = ctypes.c_uint32(999999), ctypes.c_uint8(255)
        rc = self.c.ota_receiver_chunk(ctypes.byref(st), ctypes.byref(h), payload,
                                       ctypes.byref(st_off), ctypes.byref(status))
        return rc, status.value, st_off.value

    def test_crc32_sha256_and_frame_size_match_independent_oracles(self):
        self.assertEqual(self._crc(self.app), zlib.crc32(self.app) & 0xFFFFFFFF)
        self.assertEqual(self._sha(self.app), hashlib.sha256(self.app).digest())
        self.assertEqual(self.c.ota_frame_size(CHUNK_PAYLOAD),
                         HDR_LEN + NONCE_LEN + CHUNK_PAYLOAD + TAG_LEN)
        self.assertLessEqual(self.c.ota_frame_size(CHUNK_PAYLOAD), 250)

    def test_incremental_sha256_matches_hashlib(self):
        """El SHA-256 por chunks debe coincidir con hashlib en cortes arbitrarios."""
        c = self.c
        ctx = ShaCtx()
        c.ota_sha256_init(ctypes.byref(ctx))
        data = self.app
        for cut in (1, 55, 64, 129, 160, 400):
            c.ota_sha256_init(ctypes.byref(ctx))
            for i in range(0, len(data), cut):
                piece = data[i:i + cut]
                c.ota_sha256_update(ctypes.byref(ctx), piece, len(piece))
            out = ctypes.create_string_buffer(32)
            c.ota_sha256_final(ctypes.byref(ctx), out)
            self.assertEqual(out.raw, hashlib.sha256(data).digest(),
                             f"fallo con corte de {cut} bytes")

    def test_golden_meta_session_and_headers(self):
        meta = self._meta()
        raw = self._meta_bytes(meta)
        self.assertEqual(raw.hex(), self.v["meta_hex"])
        self.assertEqual(self._crc(raw), self.v["meta_crc32"])
        m2 = Meta()
        self.assertEqual(self.c.ota_meta_decode(raw, ctypes.byref(m2)), 0)
        self.assertEqual(self._meta_bytes(m2), raw)

        sid = ctypes.create_string_buffer(8)
        self.c.ota_session_from_meta(bytes(meta.sha256), raw[36:52], sid)
        self.assertEqual(sid.raw.hex(), self.v["session_id"])

        h = self._hdr(T_BEGIN, 1, 0, META_LEN, self.v["meta_crc32"])
        self.assertEqual(self._hdr_bytes(h).hex(), self.v["begin_hdr_hex"])
        h2 = Hdr()
        self.assertEqual(self.c.ota_hdr_decode(bytes.fromhex(self.v["begin_hdr_hex"]), ctypes.byref(h2)), 0)
        self.assertEqual(self._hdr_bytes(h2), self._hdr_bytes(h))
        self.assertEqual(self._hdr_bytes(self._hdr(T_CHUNK, 2, 0, 160, self.v["chunks"][0]["crc32"])).hex(),
                         self.v["chunk0_hdr_hex"])

    def test_complete_idempotent_resumable_transfer(self):
        st = RxState()
        self.c.ota_rx_state_init(ctypes.byref(st))
        self.assertEqual(st.state, ST_IDLE)

        rc, status, off = self._begin(st)
        self.assertEqual((rc, status, off), (0, ST_OK, 0))
        self.assertEqual(st.state, ST_RECEIVING)

        # BEGIN repetido con la misma sesion: reanuda sin reiniciar
        rc, status, off = self._begin(st, seq=1)
        self.assertEqual((rc, status, off), (0, ST_OK, 0))

        self.assertEqual(self._chunk(st, 0), (1, ST_OK, 160))
        # Duplicado exacto: ACK sin escribir
        self.assertEqual(self._chunk(st, 0, seq=10), (0, ST_OK, 160))
        # Hueco: NACK con el offset esperado
        self.assertEqual(self._chunk(st, 2), (-1, ST_BAD_OFFSET, 160))
        # CRC corrupto
        self.assertEqual(self._chunk(st, 1, crc=12345), (-1, ST_BAD_CRC, 160))
        self.assertEqual(self._chunk(st, 1), (1, ST_OK, 320))
        # BEGIN de reanudacion tras corte (seq monotonicamente mayor)
        rc, status, off = self._begin(st, seq=13)
        self.assertEqual((rc, status, off), (0, ST_OK, 320))
        self.assertEqual(self._chunk(st, 2, seq=14), (1, ST_OK, 400))

        meta = self._meta()
        h = self._hdr(T_END, 20, 400, META_LEN, self.v["meta_crc32"])
        status = ctypes.c_uint8(255)
        bad = bytes(32)
        self.assertEqual(self.c.ota_receiver_end(ctypes.byref(st), ctypes.byref(h),
                                                ctypes.byref(meta), bad,
                                                ctypes.byref(status)), -1)
        self.assertEqual(status.value, ST_BAD_SHA256)
        self.assertEqual(self.c.ota_receiver_end(ctypes.byref(st), ctypes.byref(h),
                                                ctypes.byref(meta),
                                                bytes.fromhex(self.v["app_sha256"]),
                                                ctypes.byref(status)), 0)
        self.assertEqual(status.value, ST_OK)
        self.assertEqual(st.state, ST_COMMITTING)

    def test_rejects_wrong_target_session_and_oversize(self):
        st = RxState()
        self.c.ota_rx_state_init(ctypes.byref(st))
        rc, status, _ = self._begin(st, targets=1 << 3)  # cisterna, no tinaco
        self.assertEqual((rc, status), (-1, ST_BAD_TARGET))

        rc, status, _ = self._begin(st, sid=bytes(8))
        self.assertEqual((rc, status), (-1, ST_BAD_SESSION))

        meta = self._meta()
        mb = self._meta_bytes(meta)
        h = self._hdr(T_BEGIN, 1, 0, META_LEN, self._crc(mb))
        status, off = ctypes.c_uint8(255), ctypes.c_uint32()
        rc = self.c.ota_receiver_begin(ctypes.byref(st), ctypes.byref(h),
                                       ctypes.byref(meta), ROLE_TINACO_BIT,
                                       100, ctypes.byref(status), ctypes.byref(off))
        self.assertEqual((rc, status.value), (-1, ST_TOO_LARGE))

    def test_new_session_supersedes_aborted_one(self):
        """Una sesion abortada (RECEIVING) no puede secuestrar al nodo:
        un BEGIN con otra sesion la descarta y empieza de cero."""
        st = RxState()
        self.c.ota_rx_state_init(ctypes.byref(st))
        rc, status, off = self._begin(st)
        self.assertEqual((rc, status, off), (0, ST_OK, 0))
        self.assertEqual(self._chunk(st, 0, seq=10), (1, ST_OK, 160))
        self.assertEqual(st.state, ST_RECEIVING)

        # BEGIN con otro sha256 -> otra sesion; seq reinicia en 2.
        meta_b = self._meta()
        shab = bytearray(meta_b.sha256)
        shab[0] ^= 0xFF
        meta_b.sha256 = (ctypes.c_ubyte * 32)(*shab)
        mb = self._meta_bytes(meta_b)
        sid_b = ctypes.create_string_buffer(8)
        # fw_version con longitud fija (16): pasar el array c_char a un
        # parametro c_char_p lo trunca en el NUL y cambia el hash.
        fw16 = self.v["fw_version"].encode().ljust(16, b"\x00")
        self.c.ota_session_from_meta(bytes(shab), fw16, sid_b)
        h = self._hdr(T_BEGIN, 2, 0, META_LEN, self._crc(mb),
                      sid=bytes(sid_b.raw))
        status, off = ctypes.c_uint8(255), ctypes.c_uint32(999999)
        rc = self.c.ota_receiver_begin(ctypes.byref(st), ctypes.byref(h),
                                       ctypes.byref(meta_b), ROLE_TINACO_BIT,
                                       0x1E0000, ctypes.byref(status), ctypes.byref(off))
        self.assertEqual((rc, status.value, off.value), (0, ST_OK, 0))
        self.assertEqual(st.state, ST_RECEIVING)

        # El chunk de la sesion nueva en offset 0 se acepta.
        payload = self.app[self.v["chunks"][0]["offset"]:
                           self.v["chunks"][0]["offset"] + self.v["chunks"][0]["len"]]
        hc = self._hdr(T_CHUNK, 3, 0, len(payload), self._crc(payload),
                       sid=bytes(sid_b.raw))
        st_off, status = ctypes.c_uint32(999999), ctypes.c_uint8(255)
        rc = self.c.ota_receiver_chunk(ctypes.byref(st), ctypes.byref(hc), payload,
                                       ctypes.byref(st_off), ctypes.byref(status))
        self.assertEqual((rc, status.value, st_off.value), (1, ST_OK, 160))


if __name__ == "__main__":
    unittest.main()
