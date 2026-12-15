#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; fn bump(&mut self); }
struct S { n: i64 }
impl Drop for S { fn drop(&mut self) { println!("drop S{}", self.n); } }
impl Tr for S { fn get(&self) -> i64 { return self.n; } fn bump(&mut self) { self.n = self.n + 1; } }
fn need_fn<F: Fn(i64) -> i64>(f: F) {}
fn main() { let f = move |x: i64| -> i64 { return x; }; let mut g = f; let h: &mut dyn Fn(i64) -> i64 = &mut g; need_fn(&h); }
