fn main() {
    println!("Rayon threads: {}", rayon::current_num_threads());
    rayon::ThreadPoolBuilder::new().num_threads(32).build_global().unwrap();
    println!("After force 32: {}", rayon::current_num_threads());
}
