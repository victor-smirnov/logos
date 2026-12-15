#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; }
struct S { n: i64 }
impl Tr for S { fn get(&self) -> i64 { return self.n; } }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
impl<'a, T: Tr + ?Sized> Tr for &'a mut T { fn get(&self) -> i64 { return (**self).get() + 1000; } }
fn main() {
    let mut s = S { n: 1 };
    let h: &mut dyn Tr = &mut s;
    println!("{}", h.get());
}
