#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn g<F: Fn(i64) -> i64 + ?Sized>(f: &F) -> i64 { return f(1); }
fn main() { let a = 1i64; let c = move |x: i64| -> i64 { return x + a; }; let h: &dyn Fn(i64) -> i64 = &c; println!("{}", g(h)); }
