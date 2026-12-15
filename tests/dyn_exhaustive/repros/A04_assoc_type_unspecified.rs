#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; fn bump(&mut self); }
struct S { n: i64 }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
impl Tr for S { fn get(&self) -> i64 { return self.n; } fn bump(&mut self) { self.n = self.n + 1; } }
trait As { type Out; fn a(&self) -> Self::Out; }
impl As for S { type Out = i64; fn a(&self) -> i64 { return 1; } }
fn main() { let b: Box<dyn As> = Box::new(S { n: 1 }); }
