"""
Unit tests for the zmat Python C extension module.

Based on the MATLAB test suite (test/run_zmat_test.m) and demo scripts
(example/demo_zmat_basic.m, example/zmat_speedbench.m).

Usage:
    python -m pytest python/tests/test_zmat.py -v
    python -m unittest python/tests/test_zmat.py -v
"""

import struct
import time
import unittest

import zmat


class TestZmatBasic(unittest.TestCase):
    """Basic compression/decompression round-trip tests (mirrors demo_zmat_basic.m)."""

    def test_compress_decompress_bytes(self):
        """Test zlib round-trip on simple byte data."""
        data = (
            b"\x01\x00\x00\x00\x00" * 5 + b"\x00\x01\x00\x00\x00" * 5
        )  # like eye(5) uint8
        compressed = zmat.compress(data)
        self.assertIsInstance(compressed, bytes)
        self.assertGreater(len(compressed), 0)
        decompressed = zmat.decompress(compressed)
        self.assertEqual(decompressed, data)

    def test_compress_decompress_string(self):
        """Test zlib round-trip on string data (encoded to bytes)."""
        data = b"zmat toolbox test string"
        compressed = zmat.compress(data)
        decompressed = zmat.decompress(compressed)
        self.assertEqual(decompressed, data)

    def test_base64_encode_decode(self):
        """Test base64 encoding/decoding (mirrors demo_zmat_basic.m base64 test)."""
        data = b"zmat toolbox"
        encoded = zmat.encode(data, method="base64")
        self.assertIsInstance(encoded, bytes)
        self.assertGreater(len(encoded), 0)
        decoded = zmat.decode(encoded, method="base64")
        self.assertEqual(decoded, data)

    def test_base64_round_trip_binary(self):
        """Test base64 on binary data with all byte values."""
        data = bytes(range(256))
        encoded = zmat.encode(data, method="base64")
        decoded = zmat.decode(encoded, method="base64")
        self.assertEqual(decoded, data)

    def test_empty_input(self):
        """Test that empty input returns empty output."""
        self.assertEqual(zmat.compress(b""), b"")
        self.assertEqual(zmat.decompress(b""), b"")
        self.assertEqual(zmat.encode(b""), b"")
        self.assertEqual(zmat.decode(b""), b"")

    def test_single_byte(self):
        """Test compression of a single byte."""
        data = b"\x42"
        for method in ["zlib", "gzip", "base64"]:
            compressed = zmat.compress(data, method=method)
            decompressed = zmat.decompress(compressed, method=method)
            self.assertEqual(decompressed, data, f"Failed for method={method}")


class TestZmatMethods(unittest.TestCase):
    """Round-trip tests for all supported compression methods."""

    def setUp(self):
        """Create test data — similar to eye(5) as doubles (mirrors MATLAB tests)."""
        # 5x5 identity matrix as doubles (40 doubles = 320 bytes)
        self.eye5 = b""
        for i in range(5):
            for j in range(5):
                val = 1.0 if i == j else 0.0
                self.eye5 += struct.pack("<d", val)

        # highly compressible data
        self.zeros = b"\x00" * 10000

        # moderately compressible data
        self.text = b"The quick brown fox jumps over the lazy dog. " * 100

        # random-ish data (less compressible)
        self.mixed = bytes([(i * 37 + 13) & 0xFF for i in range(10000)])

    def _round_trip(self, data, method):
        """Helper: compress and decompress, assert equality."""
        compressed = zmat.compress(data, method=method)
        self.assertIsInstance(compressed, bytes)
        self.assertGreater(len(compressed), 0)
        decompressed = zmat.decompress(compressed, method=method)
        self.assertEqual(decompressed, data, f"Round-trip failed for method={method}")
        return compressed

    def test_zlib(self):
        """Test zlib round-trip on all data types."""
        self._round_trip(self.eye5, "zlib")
        self._round_trip(self.zeros, "zlib")
        self._round_trip(self.text, "zlib")
        self._round_trip(self.mixed, "zlib")

    def test_gzip(self):
        """Test gzip round-trip on all data types."""
        self._round_trip(self.eye5, "gzip")
        self._round_trip(self.zeros, "gzip")
        self._round_trip(self.text, "gzip")
        self._round_trip(self.mixed, "gzip")

    def test_lzma(self):
        """Test lzma round-trip on all data types."""
        self._round_trip(self.eye5, "lzma")
        self._round_trip(self.zeros, "lzma")
        self._round_trip(self.text, "lzma")
        self._round_trip(self.mixed, "lzma")

    def test_lzip(self):
        """Test lzip round-trip on all data types."""
        self._round_trip(self.eye5, "lzip")
        self._round_trip(self.zeros, "lzip")
        self._round_trip(self.text, "lzip")
        self._round_trip(self.mixed, "lzip")

    def test_lz4(self):
        """Test lz4 round-trip on all data types."""
        self._round_trip(self.eye5, "lz4")
        self._round_trip(self.zeros, "lz4")
        self._round_trip(self.text, "lz4")
        self._round_trip(self.mixed, "lz4")

    def test_lz4hc(self):
        """Test lz4hc round-trip on all data types."""
        self._round_trip(self.eye5, "lz4hc")
        self._round_trip(self.zeros, "lz4hc")
        self._round_trip(self.text, "lz4hc")
        self._round_trip(self.mixed, "lz4hc")

    def test_base64(self):
        """Test base64 round-trip on all data types."""
        self._round_trip(self.eye5, "base64")
        self._round_trip(self.zeros, "base64")
        self._round_trip(self.text, "base64")
        self._round_trip(self.mixed, "base64")

    def test_zstd(self):
        """Test zstd round-trip on all data types."""
        self._round_trip(self.eye5, "zstd")
        self._round_trip(self.zeros, "zstd")
        self._round_trip(self.text, "zstd")
        self._round_trip(self.mixed, "zstd")

    def test_blosc2blosclz(self):
        """Test blosc2blosclz round-trip on all data types."""
        self._round_trip(self.eye5, "blosc2blosclz")
        self._round_trip(self.zeros, "blosc2blosclz")
        self._round_trip(self.text, "blosc2blosclz")
        self._round_trip(self.mixed, "blosc2blosclz")

    def test_blosc2lz4(self):
        """Test blosc2lz4 round-trip on all data types."""
        self._round_trip(self.eye5, "blosc2lz4")
        self._round_trip(self.zeros, "blosc2lz4")
        self._round_trip(self.text, "blosc2lz4")
        self._round_trip(self.mixed, "blosc2lz4")

    def test_blosc2lz4hc(self):
        """Test blosc2lz4hc round-trip on all data types."""
        self._round_trip(self.eye5, "blosc2lz4hc")
        self._round_trip(self.zeros, "blosc2lz4hc")
        self._round_trip(self.text, "blosc2lz4hc")
        self._round_trip(self.mixed, "blosc2lz4hc")

    def test_blosc2zlib(self):
        """Test blosc2zlib round-trip on all data types."""
        self._round_trip(self.eye5, "blosc2zlib")
        self._round_trip(self.zeros, "blosc2zlib")
        self._round_trip(self.text, "blosc2zlib")
        self._round_trip(self.mixed, "blosc2zlib")

    def test_blosc2zstd(self):
        """Test blosc2zstd round-trip on all data types."""
        self._round_trip(self.eye5, "blosc2zstd")
        self._round_trip(self.zeros, "blosc2zstd")
        self._round_trip(self.text, "blosc2zstd")
        self._round_trip(self.mixed, "blosc2zstd")

    def test_zlib_compresses(self):
        """Test that zlib actually reduces size on compressible data."""
        compressed = zmat.compress(self.zeros, method="zlib")
        self.assertLess(len(compressed), len(self.zeros))

    def test_gzip_compresses(self):
        """Test that gzip actually reduces size on compressible data."""
        compressed = zmat.compress(self.zeros, method="gzip")
        self.assertLess(len(compressed), len(self.zeros))

    def test_lz4_compresses(self):
        """Test that lz4 actually reduces size on compressible data."""
        compressed = zmat.compress(self.zeros, method="lz4")
        self.assertLess(len(compressed), len(self.zeros))

    def test_zstd_compresses(self):
        """Test that zstd actually reduces size on compressible data."""
        compressed = zmat.compress(self.zeros, method="zstd")
        self.assertLess(len(compressed), len(self.zeros))

    def test_blosc2blosclz_compresses(self):
        """Test that blosc2blosclz actually reduces size on compressible data."""
        compressed = zmat.compress(self.zeros, method="blosc2blosclz")
        self.assertLess(len(compressed), len(self.zeros))


class TestZmatLowLevel(unittest.TestCase):
    """Tests for the low-level zmat.zmat() interface."""

    def test_zmat_compress_decompress(self):
        """Test zmat() with iscompress=1 and iscompress=0."""
        data = b"test data for low-level interface" * 50
        compressed = zmat.zmat(data, iscompress=1, method="zlib")
        decompressed = zmat.zmat(compressed, iscompress=0, method="zlib")
        self.assertEqual(decompressed, data)

    def test_zmat_negative_level(self):
        """Test zmat() with negative compression level (higher compression)."""
        data = b"test compression levels" * 100
        c_default = zmat.zmat(data, iscompress=1, method="zlib")
        c_max = zmat.zmat(data, iscompress=-9, method="zlib")
        # both must round-trip correctly
        self.assertEqual(zmat.zmat(c_default, iscompress=0, method="zlib"), data)
        self.assertEqual(zmat.zmat(c_max, iscompress=0, method="zlib"), data)
        # higher compression should produce smaller or equal output
        self.assertLessEqual(len(c_max), len(c_default))

    def test_zmat_method_case_insensitive(self):
        """Test that method names are case-insensitive (mirrors zmat_keylookup)."""
        data = b"case insensitive test"
        c1 = zmat.compress(data, method="zlib")
        c2 = zmat.compress(data, method="ZLIB")
        c3 = zmat.compress(data, method="Zlib")
        # all should decompress to same data
        self.assertEqual(zmat.decompress(c1, method="zlib"), data)
        self.assertEqual(zmat.decompress(c2, method="zlib"), data)
        self.assertEqual(zmat.decompress(c3, method="zlib"), data)


class TestZmatErrors(unittest.TestCase):
    """Error handling tests (mirrors run_zmat_test.m error tests)."""

    def test_unsupported_method(self):
        """Test that unsupported method raises ValueError."""
        with self.assertRaises(ValueError) as ctx:
            zmat.compress(b"test", method="nosuchmethod")
        self.assertIn("unsupported", str(ctx.exception).lower())

    def test_decompress_invalid_zlib(self):
        """Test zlib decompression of invalid data raises RuntimeError."""
        with self.assertRaises(RuntimeError):
            zmat.decompress(b"this is not zlib data", method="zlib")

    def test_decompress_invalid_gzip(self):
        """Test gzip decompression of invalid data raises RuntimeError."""
        with self.assertRaises(RuntimeError):
            zmat.decompress(b"this is not gzip data", method="gzip")

    def test_decompress_invalid_lz4(self):
        """Test lz4 decompression of invalid data raises RuntimeError."""
        with self.assertRaises(RuntimeError):
            zmat.decompress(b"this is not lz4 data at all!!", method="lz4")

    def test_decompress_invalid_lzma(self):
        """Test lzma decompression of invalid data raises RuntimeError."""
        with self.assertRaises(RuntimeError):
            zmat.decompress(b"this is not lzma data", method="lzma")

    def test_decode_invalid_base64(self):
        """Test base64 decoding of invalid data raises RuntimeError."""
        with self.assertRaises(RuntimeError):
            zmat.decode(b"!!!not-base64", method="base64")

    def test_wrong_method_decompress(self):
        """Test decompressing with wrong method raises RuntimeError
        (mirrors run_zmat_test.m wrong format tests)."""
        data = b"test wrong method" * 50
        compressed = zmat.compress(data, method="zlib")
        # try to decompress zlib data as lz4 — should fail
        with self.assertRaises(RuntimeError):
            zmat.decompress(compressed, method="lz4")

    def test_type_error_on_non_bytes(self):
        """Test that passing non-bytes input raises TypeError."""
        with self.assertRaises(TypeError):
            zmat.compress("this is a string, not bytes")
        with self.assertRaises(TypeError):
            zmat.compress(12345)
        with self.assertRaises(TypeError):
            zmat.compress([1, 2, 3])


class TestZmatLargeData(unittest.TestCase):
    """Tests with larger data (mirrors zmat_speedbench.m patterns)."""

    def _make_eye(self, n):
        """Create an n×n identity matrix as packed doubles."""
        rows = []
        for i in range(n):
            row = (
                b"\x00" * (8 * i) + struct.pack("<d", 1.0) + b"\x00" * (8 * (n - i - 1))
            )
            rows.append(row)
        return b"".join(rows)

    def _make_sequential(self, n):
        """Create n sequential uint32 values (like magic(n) data)."""
        return b"".join(struct.pack("<I", i) for i in range(n * n))

    def test_large_zeros(self):
        """Test compression of large zero-filled buffer (like zeros(500))."""
        data = b"\x00" * (500 * 500 * 8)  # 500x500 doubles
        for method in ["zlib", "gzip", "lz4", "lzma", "zstd", "blosc2blosclz"]:
            compressed = zmat.compress(data, method=method)
            self.assertLess(
                len(compressed), len(data), f"{method} did not compress zeros"
            )
            decompressed = zmat.decompress(compressed, method=method)
            self.assertEqual(decompressed, data, f"{method} round-trip failed on zeros")

    def test_large_eye(self):
        """Test compression of identity matrix (like eye(500), mirrors speedbench)."""
        data = self._make_eye(500)
        for method in ["zlib", "gzip", "lz4", "lz4hc", "zstd", "blosc2lz4"]:
            compressed = zmat.compress(data, method=method)
            decompressed = zmat.decompress(compressed, method=method)
            self.assertEqual(
                decompressed, data, f"{method} round-trip failed on eye(500)"
            )

    def test_large_sequential(self):
        """Test compression of sequential data (like magic(500))."""
        data = self._make_sequential(500)
        for method in ["zlib", "gzip", "lz4", "lzma", "zstd", "blosc2zstd"]:
            compressed = zmat.compress(data, method=method)
            decompressed = zmat.decompress(compressed, method=method)
            self.assertEqual(
                decompressed, data, f"{method} round-trip failed on sequential data"
            )


class TestZmatBytearray(unittest.TestCase):
    """Test that bytearray input works (buffer protocol)."""

    def test_bytearray_compress(self):
        """Test compression of bytearray input."""
        data = bytearray(b"bytearray test data" * 50)
        compressed = zmat.compress(data, method="zlib")
        decompressed = zmat.decompress(compressed, method="zlib")
        self.assertEqual(decompressed, bytes(data))

    def test_bytearray_base64(self):
        """Test base64 encoding of bytearray input."""
        data = bytearray(b"bytearray base64 test")
        encoded = zmat.encode(data, method="base64")
        decoded = zmat.decode(encoded, method="base64")
        self.assertEqual(decoded, bytes(data))


class TestZmatInterop(unittest.TestCase):
    """Test interoperability with Python standard library."""

    def test_gzip_interop(self):
        """Test that zmat gzip output can be decompressed by Python's gzip module."""
        import gzip
        import io

        data = b"gzip interoperability test data" * 100
        compressed = zmat.compress(data, method="gzip")

        # decompress with Python's gzip
        with gzip.open(io.BytesIO(compressed), "rb") as f:
            decompressed = f.read()

        self.assertEqual(decompressed, data)

    def test_zlib_interop(self):
        """Test that zmat zlib output can be decompressed by Python's zlib module."""
        import zlib

        data = b"zlib interoperability test data" * 100
        compressed = zmat.compress(data, method="zlib")

        # decompress with Python's zlib
        decompressed = zlib.decompress(compressed)
        self.assertEqual(decompressed, data)

    def test_python_zlib_to_zmat(self):
        """Test that Python zlib compressed data can be decompressed by zmat."""
        import zlib

        data = b"reverse interoperability test" * 100
        compressed = zlib.compress(data)

        decompressed = zmat.decompress(compressed, method="zlib")
        self.assertEqual(decompressed, data)

    def test_python_gzip_to_zmat(self):
        """Test that Python gzip compressed data can be decompressed by zmat."""
        import gzip
        import io

        data = b"reverse gzip interop test" * 100
        buf = io.BytesIO()
        with gzip.open(buf, "wb") as f:
            f.write(data)
        compressed = buf.getvalue()

        decompressed = zmat.decompress(compressed, method="gzip")
        self.assertEqual(decompressed, data)

    def test_base64_interop(self):
        """Test that zmat base64 output matches Python's base64 module."""
        import base64

        data = b"base64 interop test data"
        encoded = zmat.encode(data, method="base64")

        # zmat base64 may include newlines; strip for comparison
        zmat_clean = encoded.replace(b"\n", b"")
        py_encoded = base64.b64encode(data)
        self.assertEqual(zmat_clean, py_encoded)


class TestZmatNumpyInfo(unittest.TestCase):
    """Tests for numpy array round-trip via the info dict mechanism.

    Mirrors the MATLAB pattern:
        [ss, info] = zmat(eye(5))
        orig = zmat(ss, info)
    """

    def setUp(self):
        try:
            import numpy as np  # noqa: F401
        except ImportError:
            self.skipTest("numpy not installed")

    # ------------------------------------------------------------------
    # compress() return-value shape
    # ------------------------------------------------------------------

    def test_info_false_returns_plain_bytes(self):
        """compress() with info=False (default) returns bytes, not a tuple."""
        import numpy as np

        arr = np.eye(5)
        result = zmat.compress(arr.tobytes(), method="zlib")
        self.assertIsInstance(result, bytes)

    def test_info_true_returns_tuple(self):
        """compress(arr, info=True) returns (bytes, dict) for an ndarray."""
        import numpy as np

        arr = np.eye(5)
        result = zmat.compress(arr, info=True)
        self.assertIsInstance(result, tuple)
        self.assertEqual(len(result), 2)
        compressed, info = result
        self.assertIsInstance(compressed, bytes)
        self.assertIsInstance(info, dict)

    def test_info_true_non_ndarray_returns_tuple_with_none(self):
        """compress(bytes, info=True) returns (bytes, None) — not an error."""
        data = b"plain bytes data" * 100
        result = zmat.compress(data, info=True)
        self.assertIsInstance(result, tuple)
        compressed, info = result
        self.assertIsInstance(compressed, bytes)
        self.assertIsNone(info)

    # ------------------------------------------------------------------
    # info dict contents
    # ------------------------------------------------------------------

    def test_info_dict_fields(self):
        """info dict contains the expected keys with correct values."""
        import numpy as np

        arr = np.zeros((3, 4, 5), dtype=np.float32)
        _, info = zmat.compress(arr, method="lz4", info=True)

        self.assertEqual(info["type"], "float32")
        self.assertEqual(info["shape"], (3, 4, 5))
        self.assertEqual(info["byte"], 4)  # float32 = 4 bytes per element
        self.assertEqual(info["method"], "lz4")
        self.assertEqual(info["order"], "C")

    def test_info_dict_fortran_order(self):
        """order='F' is recorded for Fortran-contiguous arrays."""
        import numpy as np

        arr = np.asfortranarray(np.ones((6, 7), dtype=np.float64))
        _, info = zmat.compress(arr, info=True)
        self.assertEqual(info["order"], "F")

    def test_info_method_precedence_over_kwarg(self):
        """Method stored in info takes precedence over the method= kwarg."""
        import numpy as np

        arr = np.arange(100, dtype=np.float64)
        compressed, info = zmat.compress(arr, method="lz4", info=True)
        # passing a different method kwarg should be silently overridden
        restored = zmat.decompress(compressed, method="zlib", info=info)
        np.testing.assert_array_equal(restored, arr)

    # ------------------------------------------------------------------
    # round-trip correctness across dtypes and shapes
    # ------------------------------------------------------------------

    def _round_trip(self, arr, method="zlib"):
        import numpy as np

        compressed, info = zmat.compress(arr, method=method, info=True)
        restored = zmat.decompress(compressed, info=info)
        self.assertIsInstance(restored, type(arr))
        self.assertEqual(restored.dtype, arr.dtype)
        self.assertEqual(restored.shape, arr.shape)
        np.testing.assert_array_equal(restored, arr)

    def test_float64_2d(self):
        """eye(5) as float64 — the canonical MATLAB example."""
        import numpy as np

        self._round_trip(np.eye(5))

    def test_float32_2d(self):
        import numpy as np

        self._round_trip(np.eye(10, dtype=np.float32))

    def test_int32_1d(self):
        import numpy as np

        self._round_trip(np.arange(1000, dtype=np.int32))

    def test_uint8_1d(self):
        import numpy as np

        self._round_trip(np.array([0, 1, 127, 128, 255], dtype=np.uint8))

    def test_complex128(self):
        import numpy as np

        arr = np.array([1 + 2j, 3 + 4j, 5 + 6j], dtype=np.complex128)
        self._round_trip(arr)

    def test_bool_array(self):
        import numpy as np

        arr = np.array([True, False, True, True, False], dtype=bool)
        self._round_trip(arr)

    def test_3d_array(self):
        import numpy as np

        arr = np.arange(60, dtype=np.float64).reshape(3, 4, 5)
        self._round_trip(arr)

    def test_fortran_order_preserved(self):
        """Fortran-contiguous arrays are restored in F order."""
        import numpy as np

        arr = np.asfortranarray(np.random.rand(8, 12))
        compressed, info = zmat.compress(arr, info=True)
        restored = zmat.decompress(compressed, info=info)
        self.assertTrue(
            restored.flags["F_CONTIGUOUS"],
            "restored array should be Fortran-contiguous",
        )
        np.testing.assert_array_equal(restored, arr)

    def test_all_methods(self):
        """Round-trip through every supported method."""
        import numpy as np

        arr = np.arange(256, dtype=np.float32).reshape(16, 16)
        methods = [
            "zlib",
            "gzip",
            "lzma",
            "lzip",
            "lz4",
            "lz4hc",
            "zstd",
            "blosc2blosclz",
            "blosc2lz4",
            "blosc2lz4hc",
            "blosc2zlib",
            "blosc2zstd",
        ]
        for m in methods:
            with self.subTest(method=m):
                self._round_trip(arr, method=m)

    def test_returned_array_is_writable(self):
        """decompress with info must return a writable array."""
        import numpy as np

        arr = np.zeros(10, dtype=np.float64)
        compressed, info = zmat.compress(arr, info=True)
        restored = zmat.decompress(compressed, info=info)
        self.assertTrue(restored.flags["WRITEABLE"])
        restored[0] = 99.0  # must not raise

    def test_empty_array(self):
        """Zero-element arrays round-trip cleanly."""
        import numpy as np

        arr = np.array([], dtype=np.float64)
        compressed, info = zmat.compress(arr, info=True)
        self.assertEqual(info["shape"], (0,))
        restored = zmat.decompress(compressed, info=info)
        self.assertEqual(restored.shape, (0,))
        self.assertEqual(restored.dtype, arr.dtype)


class TestZmatBenchmark(unittest.TestCase):
    """Simple benchmark tests (mirrors zmat_speedbench.m).
    These verify correctness rather than enforcing timing thresholds."""

    BENCH_SIZE = 200  # smaller than MATLAB's 2000 to keep tests fast

    def _benchmark_method(self, data, method):
        """Compress and decompress, return timing and sizes."""
        t0 = time.perf_counter()
        compressed = zmat.compress(data, method=method)
        t_compress = time.perf_counter() - t0

        t0 = time.perf_counter()
        decompressed = zmat.decompress(compressed, method=method)
        t_decompress = time.perf_counter() - t0

        self.assertEqual(
            decompressed, data, f"Benchmark round-trip failed for {method}"
        )

        return {
            "method": method,
            "original": len(data),
            "compressed": len(compressed),
            "ratio": len(compressed) / len(data),
            "compress_time": t_compress,
            "decompress_time": t_decompress,
        }

    def test_benchmark_eye(self):
        """Benchmark on identity matrix data (like eye(200))."""
        n = self.BENCH_SIZE
        data = b""
        for i in range(n):
            row = (
                b"\x00" * (8 * i) + struct.pack("<d", 1.0) + b"\x00" * (8 * (n - i - 1))
            )
            data += row

        methods = [
            "zlib",
            "gzip",
            "lzma",
            "lz4",
            "lz4hc",
            "zstd",
            "blosc2blosclz",
            "blosc2lz4",
            "blosc2lz4hc",
            "blosc2zlib",
            "blosc2zstd",
        ]
        print(
            f"\n{'Method':<16} {'Size':>8} {'Ratio':>8} {'Comp(s)':>10} {'Decomp(s)':>10}"
        )
        print("-" * 56)
        for m in methods:
            r = self._benchmark_method(data, m)
            print(
                f"{r['method']:<16} {r['compressed']:>8} {r['ratio']:>8.4f} "
                f"{r['compress_time']:>10.6f} {r['decompress_time']:>10.6f}"
            )

    def test_benchmark_text(self):
        """Benchmark on text data."""
        data = b"The quick brown fox jumps over the lazy dog. " * 2000

        methods = [
            "zlib",
            "gzip",
            "lzma",
            "lz4",
            "lz4hc",
            "zstd",
            "blosc2blosclz",
            "blosc2lz4",
            "blosc2lz4hc",
            "blosc2zlib",
            "blosc2zstd",
        ]
        print(
            f"\n{'Method':<16} {'Size':>8} {'Ratio':>8} {'Comp(s)':>10} {'Decomp(s)':>10}"
        )
        print("-" * 56)
        for m in methods:
            r = self._benchmark_method(data, m)
            print(
                f"{r['method']:<16} {r['compressed']:>8} {r['ratio']:>8.4f} "
                f"{r['compress_time']:>10.6f} {r['decompress_time']:>10.6f}"
            )



class TestZmatLabelac(unittest.TestCase):
    """labelac: label arrays (the bytes jdai, pyjdata and jsonlab write for the same arrays)"""

    def setUp(self):
        try:
            import numpy as np  # noqa: F401
        except ImportError:
            self.skipTest("numpy not installed")

    MASK = [[1 if v > 18 else 0 for v in row] for row in [[35, 1, 6, 26, 19, 24], [3, 32, 7, 21, 23, 25], [31, 9, 2, 22, 27, 20],
                                                           [8, 28, 33, 17, 10, 15], [30, 5, 34, 12, 14, 16], [4, 36, 29, 13, 18, 11]]]

    def test_known_stream(self):
        import numpy as np

        # magic(6) > 18 in MATLAB's memory order: its transpose in numpy's C order
        a = np.array(self.MASK, np.uint8).T
        self.assertEqual(list(zmat.compress(a, method="labelac")), [1, 1, 6, 6, 36, 2, 0, 1, 1, 200, 255, 211, 93, 57, 173, 181, 220])

    def test_round_trips(self):
        import numpy as np

        z, y, x = np.mgrid[0:24, 0:32, 0:40]
        seg = ((x - 20) ** 2 + (y - 16) ** 2 + (z - 12) ** 2 < 100).astype(np.uint8) + (x > 30).astype(np.uint8) * 2
        for a in (seg, seg > 0, seg.astype(np.int32) * 100000 - 7, seg.astype(np.uint64) << 40, np.zeros((3, 4), np.uint8)):
            c, info = zmat.compress(a, method="labelac", info=True)
            b = zmat.decompress(c, info=info)
            self.assertTrue(np.array_equal(b, a) and b.dtype == a.dtype)
        raw = seg.astype(np.uint16).tobytes()
        self.assertEqual(zmat.compress(raw, method="labelac", typesize=2, dims=(40, 32)), zmat.compress(seg.astype(np.uint16), method="labelac"))
        with self.assertRaises(ValueError):
            zmat.compress(np.zeros(10), method="labelac")

    SLAC = [2, 1, 8, 8, 128, 2, 3, 0, 1, 2, 2, 1, 170, 255, 174, 46, 18, 5, 192, 118, 133, 178]

    def test_slabelac(self):
        import numpy as np

        # the stream jdai writes for this 4 x 8 x 8 array (C order): single-label blocks of 0 and
        # of 1, a row of mixed blocks, one element of 2
        z, y, x = np.mgrid[0:4, 0:8, 0:8]
        a = ((x >= 4) & (y >= 2)).astype(np.uint8) + 2 * ((z == 3) & (x == 0) & (y == 0)).astype(np.uint8)
        self.assertEqual(list(zmat.compress(a, method="slabelac")), self.SLAC)
        self.assertEqual(zmat.decompress(bytes(self.SLAC), method="slabelac"), a.tobytes())
        self.assertEqual(zmat.decompress(bytes(self.SLAC), method="labelac"), a.tobytes())   # (labelac reads version 2)
        z, y, x = np.mgrid[0:23, 0:30, 0:37]
        seg = ((x - 20) ** 2 + (y - 16) ** 2 + (z - 12) ** 2 < 100).astype(np.uint8) + (x > 30).astype(np.uint8) * 2
        for b in (seg, seg.astype(np.int32) * 100000 - 7, seg.astype(np.uint64) << 40):
            c, info = zmat.compress(b, method="slabelac", info=True)
            self.assertEqual(info["method"], "slabelac")
            r = zmat.decompress(c, info=info)
            self.assertTrue(np.array_equal(r, b) and r.dtype == b.dtype)
        with self.assertRaises(ValueError):
            zmat.compress(np.zeros(10), method="slabelac")


if __name__ == "__main__":
    unittest.main()
