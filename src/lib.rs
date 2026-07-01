use rayon::prelude::*;
use std::cmp::Ordering;
use std::slice;
use std::sync::OnceLock;

static RAYON_POOL: OnceLock<rayon::ThreadPool> = OnceLock::new();

type SorterCompareFn = unsafe extern "C" fn(
    task: *mut u8,
    cached: *mut i32,
    p1: *const u8,
    n1: i32,
    p2: *const u8,
    n2: i32,
) -> i32;

// 64-bit SQLite SorterRecord layout:
// int nVal      -> offset 0
// padding       -> offset 4
// union/pointer -> offset 8
// payload       -> offset 16
const SRVAL_OFFSET: usize = 16;
const MAX_INT_KEYS: usize = 4;

fn get_pool() -> &'static rayon::ThreadPool {
    RAYON_POOL.get_or_init(|| {
        rayon::ThreadPoolBuilder::new()
            .num_threads(32)
            .build()
            .unwrap()
    })
}

#[inline(always)]
fn sorter_record_value_ptr(sorter_record_addr: usize) -> *const u8 {
    (sorter_record_addr + SRVAL_OFFSET) as *const u8
}

#[inline(always)]
unsafe fn read_sqlite_varint(p: *const u8, off: &mut usize) -> u64 {
    unsafe {
        let mut v: u64 = 0;

        for _ in 0..8 {
            let b = *p.add(*off);
            *off += 1;
            v = (v << 7) | ((b & 0x7f) as u64);
            if b < 0x80 {
                return v;
            }
        }

        let b = *p.add(*off);
        *off += 1;
        (v << 8) | (b as u64)
    }
}

#[inline(always)]
fn sqlite_serial_len(serial_type: u64) -> usize {
    match serial_type {
        0 | 8 | 9 => 0,
        1 => 1,
        2 => 2,
        3 => 3,
        4 => 4,
        5 => 6,
        6 | 7 => 8,
        n if n >= 12 => ((n - 12) / 2) as usize,
        _ => 0,
    }
}

#[inline(always)]
unsafe fn decode_serial_int(record: *const u8, serial_type: u64, data_off: usize) -> i64 {
    unsafe {
        let p = record.add(data_off);

        match serial_type {
            8 => 0,
            9 => 1,
            1 => (*p as i8) as i64,
            2 => i16::from_be_bytes([*p, *p.add(1)]) as i64,
            3 => {
                let r = ((*p as i64) << 16)
                    | ((*p.add(1) as i64) << 8)
                    | (*p.add(2) as i64);

                if r & 0x800000 != 0 {
                    r | !0xFFFFFF
                } else {
                    r
                }
            }
            4 => i32::from_be_bytes([*p, *p.add(1), *p.add(2), *p.add(3)]) as i64,
            5 => {
                let r = ((*p as i64) << 40)
                    | ((*p.add(1) as i64) << 32)
                    | ((*p.add(2) as i64) << 24)
                    | ((*p.add(3) as i64) << 16)
                    | ((*p.add(4) as i64) << 8)
                    | (*p.add(5) as i64);

                if r & 0x800000000000 != 0 {
                    r | !0xFFFFFFFFFFFF
                } else {
                    r
                }
            }
            6 => i64::from_be_bytes([
                *p,
                *p.add(1),
                *p.add(2),
                *p.add(3),
                *p.add(4),
                *p.add(5),
                *p.add(6),
                *p.add(7),
            ]),
            _ => 0,
        }
    }
}

#[inline(always)]
unsafe fn decode_nth_int(record: *const u8, col_idx: usize) -> i64 {
    unsafe {
        let mut header_off = 0usize;
        let header_size = read_sqlite_varint(record, &mut header_off) as usize;
        let mut data_off = header_size;

        for i in 0..=col_idx {
            if header_off >= header_size {
                return 0;
            }

            let serial_type = read_sqlite_varint(record, &mut header_off);
            let len = sqlite_serial_len(serial_type);

            if i == col_idx {
                return decode_serial_int(record, serial_type, data_off);
            }

            data_off += len;
        }

        0
    }
}

#[inline(always)]
fn cmp_int_keys(a: &[i64; MAX_INT_KEYS], b: &[i64; MAX_INT_KEYS], ncols: usize) -> Ordering {
    for i in 0..ncols {
        let ord = a[i].cmp(&b[i]);
        if ord != Ordering::Equal {
            return ord;
        }
    }
    Ordering::Equal
}

#[unsafe(no_mangle)]
pub extern "C" fn ultra_sort_multi_integers(
    ptr: *mut *mut u8,
    len: usize,
    num_cols: usize,
    descending: i32,
) {
    if len < 2 || ptr.is_null() || num_cols == 0 {
        return;
    }

    let ptr_addr = ptr as usize;
    let is_desc = descending != 0;
    let ncols = num_cols.min(MAX_INT_KEYS);

    get_pool().install(move || {
        let slice = unsafe { slice::from_raw_parts_mut(ptr_addr as *mut usize, len) };

        let mut pairs: Vec<([i64; MAX_INT_KEYS], usize)> = slice
            .par_iter()
            .map(|&addr| {
                let record = sorter_record_value_ptr(addr);
                let mut keys = [0i64; MAX_INT_KEYS];

                for i in 0..ncols {
                    keys[i] = unsafe { decode_nth_int(record, i) };
                }

                (keys, addr)
            })
            .collect();

        if is_desc {
            pairs.par_sort_unstable_by(|a, b| cmp_int_keys(&b.0, &a.0, ncols));
        } else {
            pairs.par_sort_unstable_by(|a, b| cmp_int_keys(&a.0, &b.0, ncols));
        }

        for (dst, pair) in slice.iter_mut().zip(pairs.iter()) {
            *dst = pair.1;
        }
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn ultra_sort_integers(ptr: *mut *mut u8, len: usize, descending: i32) {
    ultra_sort_multi_integers(ptr, len, 1, descending);
}

#[unsafe(no_mangle)]
pub extern "C" fn ultra_sort_pointers(
    ptr: *mut *mut u8,
    len: usize,
    task: *mut u8,
    compare: SorterCompareFn,
) {
    if len < 2 || ptr.is_null() {
        return;
    }

    let ptr_addr = ptr as usize;
    let task_addr = task as usize;
    let cmp_addr = compare as usize;

    get_pool().install(move || {
        let slice = unsafe { slice::from_raw_parts_mut(ptr_addr as *mut usize, len) };

        slice.par_sort_unstable_by(move |&a, &b| unsafe {
            let cmp: SorterCompareFn = std::mem::transmute(cmp_addr);

            let pa = a as *const u8;
            let pb = b as *const u8;

            let n1 = *(pa as *const i32);
            let n2 = *(pb as *const i32);

            let d1 = pa.add(SRVAL_OFFSET);
            let d2 = pb.add(SRVAL_OFFSET);

            let mut cached: i32 = 0;
            cmp(
                task_addr as *mut u8,
                &mut cached,
                d1,
                n1,
                d2,
                n2,
            )
            .cmp(&0)
        });
    });
}

#[repr(C)]
#[derive(Debug, Clone)]
pub struct RecordFFI {
    pub cols: [i64; 6],
}

#[unsafe(no_mangle)]
pub extern "C" fn ultra_parallel_sort(ptr: *mut RecordFFI, len: usize) {
    if len < 2 || ptr.is_null() {
        return;
    }

    let ptr_addr = ptr as usize;

    get_pool().install(move || {
        let records = unsafe { slice::from_raw_parts_mut(ptr_addr as *mut RecordFFI, len) };
        records.par_sort_unstable_by(|a, b| a.cols.cmp(&b.cols));
    });
}