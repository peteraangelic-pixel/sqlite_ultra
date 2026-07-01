use rayon::prelude::*;
use std::slice;
use std::sync::OnceLock;
use std::time::Instant;

static RAYON_POOL: OnceLock<rayon::ThreadPool> = OnceLock::new();

#[inline]
fn timing_enabled() -> bool {
    static ON: OnceLock<bool> = OnceLock::new();
    *ON.get_or_init(|| std::env::var("ULTRA_TIMING").is_ok())
}

type SorterCompareFn = unsafe extern "C" fn(
    task: *mut u8, cached: *mut i32,
    p1: *const u8, n1: i32,
    p2: *const u8, n2: i32,
) -> i32;

const SRVAL_OFFSET: usize = 16;

unsafe fn read_sqlite_varint(p: *const u8) -> (u64, usize) {
    let mut v = 0u64;
    for i in 0..8 {
        let b = unsafe { *p.add(i) };
        v = (v << 7) | u64::from(b & 0x7f);
        if (b & 0x80) == 0 {
            return (v, i + 1);
        }
    }
    let b = unsafe { *p.add(8) };
    ((v << 8) | u64::from(b), 9)
}

fn sqlite_serial_len(typ: u64) -> Option<usize> {
    match typ {
        0 | 8 | 9 => Some(0),
        1 => Some(1),
        2 => Some(2),
        3 => Some(3),
        4 => Some(4),
        5 => Some(6),
        6 | 7 => Some(8),
        10 | 11 => None,
        n if n >= 12 => Some(((n - 12) / 2) as usize),
        _ => None,
    }
}

fn decode_sqlite_int_value(typ: u64, v: *const u8) -> Option<i64> {
    unsafe {
        Some(match typ {
            8 => 0,
            9 => 1,
            1 => (*v as i8) as i64,
            2 => i16::from_be_bytes([*v, *v.add(1)]) as i64,
            3 => {
                let r = ((*v as i64) << 16) | ((*v.add(1) as i64) << 8) | (*v.add(2) as i64);
                if r & 0x800000 != 0 { r | !0xFFFFFF } else { r }
            }
            4 => i32::from_be_bytes([*v, *v.add(1), *v.add(2), *v.add(3)]) as i64,
            5 => {
                let r = ((*v as i64) << 40)
                    | ((*v.add(1) as i64) << 32)
                    | ((*v.add(2) as i64) << 24)
                    | ((*v.add(3) as i64) << 16)
                    | ((*v.add(4) as i64) << 8)
                    | (*v.add(5) as i64);
                if r & 0x800000000000i64 != 0 { r | !0xFFFFFFFFFFFFi64 } else { r }
            }
            6 => i64::from_be_bytes([
                *v,
                *v.add(1),
                *v.add(2),
                *v.add(3),
                *v.add(4),
                *v.add(5),
                *v.add(6),
                *v.add(7),
            ]),
            _ => return None,
        })
    }
}

fn decode_sqlite_int_keys<const N: usize>(addr: usize) -> Option<[i64; N]> {
    unsafe {
        let p = (addr + SRVAL_OFFSET) as *const u8;
        let (hdr, mut idx) = read_sqlite_varint(p);
        let hdr = hdr as usize;
        let mut types = [0u64; N];
        let mut offsets = [0usize; N];
        let mut value_offset = hdr;

        for i in 0..N {
            if idx >= hdr {
                return None;
            }
            let (typ, n_typ) = read_sqlite_varint(p.add(idx));
            idx += n_typ;
            types[i] = typ;
            offsets[i] = value_offset;
            value_offset += sqlite_serial_len(typ)?;
        }

        let mut keys = [0i64; N];
        for i in 0..N {
            keys[i] = decode_sqlite_int_value(types[i], p.add(offsets[i]))?;
        }
        Some(keys)
    }
}

#[derive(Clone, Copy)]
struct Keyed1 {
    k0: i64,
    ptr: usize,
}

#[derive(Clone, Copy)]
struct Keyed2 {
    k0: i64,
    k1: i64,
    ptr: usize,
}

#[derive(Clone, Copy)]
struct Keyed3 {
    k0: i64,
    k1: i64,
    k2: i64,
    ptr: usize,
}

fn is_desc(sort_flags: &[u8], idx: usize) -> bool {
    (sort_flags[idx] & 0x01) != 0
}

fn apply_sort_flag(ord: std::cmp::Ordering, desc: bool) -> std::cmp::Ordering {
    if desc { ord.reverse() } else { ord }
}

fn cmp_key2(a: &Keyed2, b: &Keyed2, sort_flags: &[u8]) -> std::cmp::Ordering {
    let ord0 = apply_sort_flag(a.k0.cmp(&b.k0), is_desc(sort_flags, 0));
    if ord0 != std::cmp::Ordering::Equal {
        return ord0;
    }
    apply_sort_flag(a.k1.cmp(&b.k1), is_desc(sort_flags, 1))
}

fn cmp_key3(a: &Keyed3, b: &Keyed3, sort_flags: &[u8]) -> std::cmp::Ordering {
    let ord0 = apply_sort_flag(a.k0.cmp(&b.k0), is_desc(sort_flags, 0));
    if ord0 != std::cmp::Ordering::Equal {
        return ord0;
    }
    let ord1 = apply_sort_flag(a.k1.cmp(&b.k1), is_desc(sort_flags, 1));
    if ord1 != std::cmp::Ordering::Equal {
        return ord1;
    }
    apply_sort_flag(a.k2.cmp(&b.k2), is_desc(sort_flags, 2))
}

fn sort_keyed1(slice: &mut [usize], sort_flags: &[u8]) -> i32 {
    let t = timing_enabled();
    let t0 = Instant::now();
    let keyed: Option<Vec<Keyed1>> = slice
        .par_iter()
        .map(|&addr| decode_sqlite_int_keys::<1>(addr).map(|k| Keyed1 { k0: k[0], ptr: addr }))
        .collect();
    let Some(mut keyed) = keyed else {
        if t { eprintln!("[ultra] keyed1 FALLBACK (decode None) n={}", slice.len()); }
        return 0;
    };
    let t1 = Instant::now();

    if is_desc(sort_flags, 0) {
        keyed.par_sort_unstable_by(|a, b| b.k0.cmp(&a.k0));
    } else {
        keyed.par_sort_unstable_by(|a, b| a.k0.cmp(&b.k0));
    }
    let t2 = Instant::now();
    slice.iter_mut().zip(keyed.iter()).for_each(|(out, row)| {
        *out = row.ptr;
    });
    if t {
        eprintln!(
            "[ultra] keyed1 n={} decode+collect={:.3}s sort={:.3}s writeback={:.3}s",
            slice.len(),
            (t1 - t0).as_secs_f64(),
            (t2 - t1).as_secs_f64(),
            t2.elapsed().as_secs_f64()
        );
    }
    1
}

fn sort_keyed2(slice: &mut [usize], sort_flags: &[u8]) -> i32 {
    let keyed: Option<Vec<Keyed2>> = slice
        .par_iter()
        .map(|&addr| {
            decode_sqlite_int_keys::<2>(addr).map(|k| Keyed2 {
                k0: k[0],
                k1: k[1],
                ptr: addr,
            })
        })
        .collect();
    let Some(mut keyed) = keyed else {
        return 0;
    };

    keyed.par_sort_unstable_by(|a, b| cmp_key2(a, b, sort_flags));
    slice.iter_mut().zip(keyed.iter()).for_each(|(out, row)| {
        *out = row.ptr;
    });
    1
}

#[allow(dead_code)]
fn timing_report3(n: usize, t0: Instant, t1: Instant, t2: Instant) {
    if timing_enabled() {
        eprintln!(
            "[ultra] keyed3 n={} decode+collect={:.3}s sort={:.3}s writeback={:.3}s",
            n,
            (t1 - t0).as_secs_f64(),
            (t2 - t1).as_secs_f64(),
            t2.elapsed().as_secs_f64()
        );
    }
}

fn sort_keyed3(slice: &mut [usize], sort_flags: &[u8]) -> i32 {
    let t0 = Instant::now();
    let keyed: Option<Vec<Keyed3>> = slice
        .par_iter()
        .map(|&addr| {
            decode_sqlite_int_keys::<3>(addr).map(|k| Keyed3 {
                k0: k[0],
                k1: k[1],
                k2: k[2],
                ptr: addr,
            })
        })
        .collect();
    let Some(mut keyed) = keyed else {
        return 0;
    };
    let t1 = Instant::now();

    keyed.par_sort_unstable_by(|a, b| cmp_key3(a, b, sort_flags));
    let t2 = Instant::now();
    slice.iter_mut().zip(keyed.iter()).for_each(|(out, row)| {
        *out = row.ptr;
    });
    timing_report3(slice.len(), t0, t1, t2);
    1
}

fn compare_sorter_records(task_addr: usize, cmp_addr: usize, a: usize, b: usize) -> std::cmp::Ordering {
    unsafe {
        let cmp: SorterCompareFn = std::mem::transmute(cmp_addr);
        let pa = a as *const u8;
        let pb = b as *const u8;
        let n1 = *(pa as *const i32);
        let d1 = pa.add(SRVAL_OFFSET);
        let n2 = *(pb as *const i32);
        let d2 = pb.add(SRVAL_OFFSET);
        let mut bc: i32 = 0;
        cmp(task_addr as *mut u8, &mut bc, d1, n1, d2, n2).cmp(&0)
    }
}

fn get_pool() -> &'static rayon::ThreadPool {
    RAYON_POOL.get_or_init(|| {
        rayon::ThreadPoolBuilder::new()
            .num_threads(32)
            .build()
            .unwrap()
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn ultra_sort_integers(
    ptr: *mut *mut u8, len: usize, descending: i32,
) {
    if len < 2 || ptr.is_null() { return; }
    let ptr_addr = ptr as usize;
    get_pool().install(move || {
        let slice = unsafe { slice::from_raw_parts_mut(ptr_addr as *mut usize, len) };
        let flags = [if descending != 0 { 0x01 } else { 0x00 }];
        let _ = sort_keyed1(slice, &flags);
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn ultra_sort_multi_integers(
    ptr: *mut *mut u8,
    len: usize,
    n_key: usize,
    sort_flags: *const u8,
) -> i32 {
    if len < 2 || ptr.is_null() { return 1; }
    if n_key == 0 || sort_flags.is_null() { return 0; }
    let ptr_addr = ptr as usize;
    let flags = unsafe { slice::from_raw_parts(sort_flags, n_key) }.to_vec();
    get_pool().install(move || -> i32 {
        let slice = unsafe { slice::from_raw_parts_mut(ptr_addr as *mut usize, len) };
        match n_key {
            1 => sort_keyed1(slice, &flags),
            2 => sort_keyed2(slice, &flags),
            3 => sort_keyed3(slice, &flags),
            _ => 0,
        }
    })
}

/// Physically gather the sorted records into a fresh contiguous buffer so that
/// SQLite's single-threaded output iteration walks memory sequentially instead
/// of chasing randomly-scattered records (the real ORDER BY bottleneck).
///
/// `pp[0..len]` are SorterRecord* in sorted order. `new_buf` is a C-allocated
/// buffer of at least `sum(round8(16 + nVal))` bytes (== sorter iMemory). Each
/// record's 16-byte header + nVal data bytes are copied in sorted order; the
/// `u.pNext` field (offset 8) is rewritten to point at the next contiguous
/// record within `new_buf`, and 0 for the last one.
#[unsafe(no_mangle)]
pub extern "C" fn ultra_gather_sorted(
    pp: *const *const u8,
    len: usize,
    new_buf: *mut u8,
) {
    if len == 0 || pp.is_null() || new_buf.is_null() {
        return;
    }
    let t = timing_enabled();
    let t0 = Instant::now();
    let pp_addr = pp as usize;
    let buf_addr = new_buf as usize;
    get_pool().install(move || {
        let ptrs = unsafe { slice::from_raw_parts(pp_addr as *const usize, len) };

        // Phase 1 (parallel): record footprints = round8(16 + nVal).
        let sizes: Vec<usize> = ptrs
            .par_iter()
            .map(|&rec| {
                let nval = unsafe { *(rec as *const i32) } as usize;
                (16 + nval + 7) & !7
            })
            .collect();

        // Phase 2 (serial, cache-friendly): prefix sum over the contiguous
        // `sizes` vec -> destination offsets. No record access here.
        let mut offsets = vec![0usize; len];
        let mut acc = 0usize;
        for j in 0..len {
            offsets[j] = acc;
            acc += sizes[j];
        }

        // Phase 3 (parallel): copy each record to its slot and fix pNext.
        ptrs.par_iter().enumerate().for_each(|(j, &rec)| {
            let off = offsets[j];
            let nval = unsafe { *(rec as *const i32) } as usize;
            let src = rec as *const u8;
            let dst = (buf_addr + off) as *mut u8;
            let next: usize = if j + 1 < len { buf_addr + off + sizes[j] } else { 0 };
            unsafe {
                std::ptr::copy_nonoverlapping(src, dst, 16 + nval);
                *(dst.add(8) as *mut usize) = next;
            }
        });
    });
    if t {
        eprintln!("[ultra] gather n={} time={:.3}s", len, t0.elapsed().as_secs_f64());
    }
}

/// Sort a raw pointer array ascending by address value. Used before freeing
/// scattered per-record allocations so the allocator walks its metadata in
/// address order (cache-friendly) instead of random sorted order.
#[unsafe(no_mangle)]
pub extern "C" fn ultra_sort_addr(pp: *mut usize, len: usize) {
    if len < 2 || pp.is_null() {
        return;
    }
    let t = timing_enabled();
    let t0 = Instant::now();
    let addr = pp as usize;
    get_pool().install(move || {
        let s = unsafe { slice::from_raw_parts_mut(addr as *mut usize, len) };
        s.par_sort_unstable();
    });
    if t {
        eprintln!("[ultra] sort_addr n={} time={:.3}s", len, t0.elapsed().as_secs_f64());
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn ultra_sort_pointers(
    ptr: *mut *mut u8, len: usize, task: *mut u8, compare: SorterCompareFn,
) {
    if len < 2 || ptr.is_null() { return; }
    let ptr_addr = ptr as usize;
    let task_addr = task as usize;
    let cmp_addr = compare as usize;
    {
        let slice = unsafe { slice::from_raw_parts_mut(ptr_addr as *mut usize, len) };
        slice.sort_by(|&a, &b| compare_sorter_records(task_addr, cmp_addr, a, b));
    }
}

#[repr(C)] #[derive(Debug, Clone)]
pub struct RecordFFI { pub cols: [i64; 6] }

#[unsafe(no_mangle)]
pub extern "C" fn ultra_parallel_sort(ptr: *mut RecordFFI, len: usize) {
    if len < 2 || ptr.is_null() { return; }
    let ptr_addr = ptr as usize;
    get_pool().install(move || {
        let records = unsafe { slice::from_raw_parts_mut(ptr_addr as *mut RecordFFI, len) };
        records.par_sort_unstable_by(|a, b| a.cols.cmp(&b.cols));
    });
}
