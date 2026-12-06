use std::process::Command;
fn main() {
    let n: usize = std::env::args().nth(1).unwrap().parse().unwrap();
    for _ in 0..n { Command::new("true").status().unwrap(); }
    let h: Vec<_> = (0..4).map(|i| std::thread::Builder::new().name(format!("rs-worker-{i}")).spawn(|| ()).unwrap()).collect();
    for t in h { t.join().unwrap(); }
}
