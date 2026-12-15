#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn bump(&mut self) -> i64; }
struct S { n: i64 }
impl Tr for S { fn bump(&mut self) -> i64 { self.n = self.n + 1; return self.n; } }
fn main() { let mut s = S { n: 1 }; let mut v: Vec<&mut dyn Tr> = vec![&mut s]; println!("{}", v[0].bump()); }
