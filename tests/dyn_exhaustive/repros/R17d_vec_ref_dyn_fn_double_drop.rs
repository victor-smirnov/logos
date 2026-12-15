#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; }
struct S { n: i64 }
impl Tr for S { fn get(&self) -> i64 { return self.n; } }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
impl S { fn k(&self) -> i64 { return self.n; } }
fn main() {
    let cap = S { n: 1 };
    let c1 = move |x: i64| -> i64 { return x + cap.k(); };
    let h: &dyn Fn(i64) -> i64 = &c1;
    let v: Vec<&dyn Fn(i64) -> i64> = vec![h];
    println!("end");
}
