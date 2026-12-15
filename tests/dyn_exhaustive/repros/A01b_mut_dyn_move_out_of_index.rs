#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; fn bump(&mut self); }
struct S { n: i64 }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
impl Tr for S { fn get(&self) -> i64 { return self.n; } fn bump(&mut self) { self.n = self.n + 1; } }
fn main() { let mut s = S { n: 1 }; let v: Vec<&mut dyn Tr> = vec![&mut s]; let y = v[0]; y.bump(); }
