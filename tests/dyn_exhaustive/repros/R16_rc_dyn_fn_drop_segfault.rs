#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; }
struct S { n: i64 }
impl Tr for S { fn get(&self) -> i64 { return self.n; } }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
fn main() {
    let x: Rc<dyn Fn(i64) -> i64> = Rc::new(move |x: i64| -> i64 { return x + 1; });
    drop(x);
    println!("dropped");
}
