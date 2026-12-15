#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; fn bump(&mut self); }
struct S { n: i64 }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
impl Tr for S { fn get(&self) -> i64 { return self.n; } fn bump(&mut self) { self.n = self.n + 1; } }
trait NG { fn g<T>(&self, t: T); }
impl NG for S { fn g<T>(&self, t: T) {} }
fn main() { let b: Box<dyn NG> = Box::new(S { n: 1 }); }
