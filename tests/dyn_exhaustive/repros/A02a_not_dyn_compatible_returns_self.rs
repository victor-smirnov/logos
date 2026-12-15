#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; fn bump(&mut self); }
struct S { n: i64 }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
impl Tr for S { fn get(&self) -> i64 { return self.n; } fn bump(&mut self) { self.n = self.n + 1; } }
trait NS { fn me(&self) -> Self; }
impl NS for S { fn me(&self) -> Self { return S { n: self.n }; } }
fn main() { let b: Box<dyn NS> = Box::new(S { n: 1 }); }
