use rayon::prelude::*;
use std::slice;
use std::sync::OnceLock;

static RAYON_POOL: OnceLock<rayon::ThreadPool> = OnceLock::new();

type SorterCompareFn = unsafe extern "C" fn(
    task: *mut u8, cached: *mut i32,
    p1: *const u8, n1: i32,
    p2: *const u8, n2: i32,
) -> i32;

const SRVAL_OFFSET: usize = 16;

fn decode_sqlite_int(addr: usize) -> i64 {
    unsafe {
        let p = addr as *const u8;
        let hdr = *p as usize;
        let typ = *p.add(1);
        let v = p.add(hdr);
        match typ {
            8 => 0, 9 => 1,
            1 => (*v as i8) as i64,
            2 => ((*v as i64) << 8) | (*v.add(1) as i64),
            3 => { let r = ((*v as i64)<<16)|((*v.add(1) as i64)<<8)|(*v.add(2) as i64); if r&0x800000!=0{r|!0xFFFFFF}else{r} }
            4 => { let r = ((*v as i64)<<24)|((*v.add(1) as i64)<<16)|((*v.add(2) as i64)<<8)|(*v.add(3) as i64); if r&0x80000000!=0{r|!0xFFFFFFFF}else{r} }
            5 => { let r = ((*v as i64)<<40)|((*v.add(1) as i64)<<32)|((*v.add(2) as i64)<<24)|((*v.add(3) as i64)<<16)|((*v.add(4) as i64)<<8)|(*v.add(5) as i64); if r&0x800000000000i64!=0{r|!0xFFFFFFFFFFFFi64}else{r} }
            6 => ((*v as i64)<<56)|((*v.add(1) as i64)<<48)|((*v.add(2) as i64)<<40)|((*v.add(3) as i64)<<32)|((*v.add(4) as i64)<<24)|((*v.add(5) as i64)<<16)|((*v.add(6) as i64)<<8)|(*v.add(7) as i64),
            _ => 0,
        }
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
        let mut keyed: Vec<(i64, usize)> = slice
            .par_iter()
            .map(|&addr| (decode_sqlite_int(addr), addr))
            .collect();
        if descending != 0 {
            keyed.par_sort_unstable_by(|a, b| b.0.cmp(&a.0));
        } else {
            keyed.par_sort_unstable_by(|a, b| a.0.cmp(&b.0));
        }
        slice.iter_mut().zip(keyed.iter()).for_each(|(out, (_, addr))| {
            *out = *addr;
        });
    });
}

#[unsafe(no_mangle)]
pub extern "C" fn ultra_sort_pointers(
    ptr: *mut *mut u8, len: usize, task: *mut u8, compare: SorterCompareFn,
) {
    if len < 2 || ptr.is_null() { return; }
    let ptr_addr = ptr as usize;
    let task_addr = task as usize;
    let cmp_addr = compare as usize;
    get_pool().install(move || {
        let slice = unsafe { slice::from_raw_parts_mut(ptr_addr as *mut usize, len) };
        slice.par_sort_unstable_by(move |&a, &b| {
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
        });
    });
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