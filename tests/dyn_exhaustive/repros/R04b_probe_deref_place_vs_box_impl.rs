#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; }
struct S { n: i64 }
impl Tr for S { fn get(&self) -> i64 { return self.n; } }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
impl<T: Tr + ?Sized> Tr for Box<T> { fn get(&self) -> i64 { return (**self).get() + 1000; } }
fn main() {
    let mut o: Option<Box<dyn Tr>> = Some(Box::new(S { n: 1 }));
    if let Some(p) = &mut o { println!("{} {}", (*p).get(), p.get()); }
    let b: Box<dyn Tr> = Box::new(S { n: 2 });
    let r = &b;
    println!("{} {}", b.get(), (*r).get());
}
