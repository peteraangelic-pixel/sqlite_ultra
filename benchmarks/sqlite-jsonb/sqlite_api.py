"""Minimal ctypes wrapper around a compiled SQLite amalgamation.

Only what the JSONB benchmark needs: open/close, exec, prepared statements,
binding and row access. ctypes releases the GIL during sqlite3_step(), so
multi-thread read scaling can be measured from Python.
"""
import ctypes
from ctypes import c_char_p, c_int, c_int64, c_double, c_void_p, POINTER, byref

SQLITE_OK = 0
SQLITE_ROW = 100
SQLITE_DONE = 101

SQLITE_OPEN_READWRITE = 0x00000002
SQLITE_OPEN_CREATE = 0x00000004
SQLITE_OPEN_URI = 0x00000040
SQLITE_OPEN_MEMORY = 0x00000080
SQLITE_OPEN_NOMUTEX = 0x00008000

SQLITE_TRANSIENT = c_void_p(-1)  # (void*)-1 : SQLite copies the buffer

_lib = None


def load(path):
    global _lib
    lib = ctypes.CDLL(path)
    sig = [
        ("sqlite3_open_v2", [c_char_p, POINTER(c_void_p), c_int, c_char_p], c_int),
        ("sqlite3_close_v2", [c_void_p], c_int),
        ("sqlite3_exec", [c_void_p, c_char_p, c_void_p, c_void_p, POINTER(c_char_p)], c_int),
        ("sqlite3_prepare_v2", [c_void_p, c_char_p, c_int, POINTER(c_void_p), POINTER(c_char_p)], c_int),
        ("sqlite3_step", [c_void_p], c_int),
        ("sqlite3_reset", [c_void_p], c_int),
        ("sqlite3_finalize", [c_void_p], c_int),
        ("sqlite3_column_count", [c_void_p], c_int),
        ("sqlite3_column_type", [c_void_p, c_int], c_int),
        ("sqlite3_column_int64", [c_void_p, c_int], c_int64),
        ("sqlite3_column_double", [c_void_p, c_int], c_double),
        ("sqlite3_column_blob", [c_void_p, c_int], c_void_p),
        ("sqlite3_column_bytes", [c_void_p, c_int], c_int),
        ("sqlite3_bind_text", [c_void_p, c_int, c_char_p, c_int, c_void_p], c_int),
        ("sqlite3_bind_blob", [c_void_p, c_int, c_char_p, c_int, c_void_p], c_int),
        ("sqlite3_bind_int64", [c_void_p, c_int, c_int64], c_int),
        ("sqlite3_bind_double", [c_void_p, c_int, c_double], c_int),
        ("sqlite3_bind_null", [c_void_p, c_int], c_int),
        ("sqlite3_busy_timeout", [c_void_p, c_int], c_int),
        ("sqlite3_errmsg", [c_void_p], c_char_p),
        ("sqlite3_changes", [c_void_p], c_int),
        ("sqlite3_libversion", [], c_char_p),
        ("sqlite3_sourceid", [], c_char_p),
    ]
    for name, argtypes, restype in sig:
        f = getattr(lib, name)
        f.argtypes = argtypes
        f.restype = restype
    _lib = lib
    return lib


def lib():
    return _lib


def version():
    return _lib.sqlite3_libversion().decode()


class DB:
    def __init__(self, path=":memory:", busy_ms=10000, flags=None):
        if flags is None:
            flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_URI | SQLITE_OPEN_NOMUTEX
        self.h = c_void_p()
        rc = _lib.sqlite3_open_v2(path.encode(), byref(self.h), flags, None)
        if rc != SQLITE_OK:
            raise RuntimeError("sqlite3_open_v2 failed rc=%d: %s" % (rc, self.errmsg()))
        _lib.sqlite3_busy_timeout(self.h, busy_ms)

    def errmsg(self):
        return _lib.sqlite3_errmsg(self.h).decode(errors="replace")

    def exec(self, sql):
        err = c_char_p()
        rc = _lib.sqlite3_exec(self.h, sql.encode(), None, None, byref(err))
        if rc != SQLITE_OK:
            msg = err.value.decode() if err.value else self.errmsg()
            raise RuntimeError("exec rc=%d: %s | SQL: %s" % (rc, msg, sql[:400]))

    def prepare(self, sql):
        return Stmt(self, sql)

    def query(self, sql, params=()):
        st = self.prepare(sql)
        try:
            st.bind(params)
            return st.rows()
        finally:
            st.finalize()

    def scalar(self, sql, params=()):
        rows = self.query(sql, params)
        return rows[0][0] if rows else None

    def db_size_bytes(self):
        ps = self.scalar("PRAGMA page_size")
        pc = self.scalar("PRAGMA page_count")
        return ps * pc

    def close(self):
        _lib.sqlite3_close_v2(self.h)


class Stmt:
    def __init__(self, db, sql):
        self.h = c_void_p()
        tail = c_char_p()
        rc = _lib.sqlite3_prepare_v2(db.h, sql.encode(), -1, byref(self.h), byref(tail))
        if rc != SQLITE_OK:
            raise RuntimeError("prepare rc=%d: %s | SQL: %s" % (rc, db.errmsg(), sql[:400]))

    def bind(self, params):
        for i, p in enumerate(params, 1):
            if p is None:
                rc = _lib.sqlite3_bind_null(self.h, i)
            elif isinstance(p, int):
                rc = _lib.sqlite3_bind_int64(self.h, i, p)
            elif isinstance(p, float):
                rc = _lib.sqlite3_bind_double(self.h, i, p)
            elif isinstance(p, str):
                b = p.encode()
                rc = _lib.sqlite3_bind_text(self.h, i, b, len(b), SQLITE_TRANSIENT)
            elif isinstance(p, (bytes, bytearray, memoryview)):
                b = bytes(p)
                rc = _lib.sqlite3_bind_blob(self.h, i, b, len(b), SQLITE_TRANSIENT)
            else:
                raise TypeError("unsupported bind type: %r" % type(p))
            if rc != SQLITE_OK:
                raise RuntimeError("bind rc=%d at %d" % (rc, i))

    def step(self):
        return _lib.sqlite3_step(self.h)

    def reset(self):
        return _lib.sqlite3_reset(self.h)

    def row(self):
        out = []
        for c in range(_lib.sqlite3_column_count(self.h)):
            t = _lib.sqlite3_column_type(self.h, c)
            if t == 1:
                out.append(_lib.sqlite3_column_int64(self.h, c))
            elif t == 2:
                out.append(_lib.sqlite3_column_double(self.h, c))
            elif t in (3, 4):
                n = _lib.sqlite3_column_bytes(self.h, c)
                p = _lib.sqlite3_column_blob(self.h, c)
                raw = ctypes.string_at(p, n) if n else b""
                out.append(raw.decode() if t == 3 else raw)
            else:
                out.append(None)
        return out

    def rows(self):
        out = []
        while True:
            rc = self.step()
            if rc == SQLITE_ROW:
                out.append(self.row())
            elif rc == SQLITE_DONE:
                return out
            else:
                raise RuntimeError("step rc=%d" % rc)

    def finalize(self):
        _lib.sqlite3_finalize(self.h)
