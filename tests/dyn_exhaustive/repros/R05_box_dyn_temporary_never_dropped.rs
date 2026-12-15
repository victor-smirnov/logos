#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; }
struct S { n: i64 }
impl Tr for S { fn get(&self) -> i64 { return self.n; } }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
fn mk() -> Box<dyn Tr> { return Box::new(S { n: 1 }); }
fn main() {
    println!("{}", mk().get());
    println!("end");
}
