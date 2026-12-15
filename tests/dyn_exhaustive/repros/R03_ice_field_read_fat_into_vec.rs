#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; }
struct S { n: i64 }
impl Tr for S { fn get(&self) -> i64 { return self.n; } }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
struct W<'a> { h: &'a dyn Tr }
fn main() {
    let s = S { n: 1 };
    let w = W { h: &s };
    let v: Vec<&dyn Tr> = vec![w.h];
    println!("{}", v[0].get());
}
