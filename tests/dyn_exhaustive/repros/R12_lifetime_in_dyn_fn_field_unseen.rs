#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
struct W<'a> { h: &'a dyn Fn(i64) -> i64 }
fn main() { let a = 1i64; let c = move |x: i64| -> i64 { return x + a; }; let w = W { h: &c }; println!("{}", (w.h)(1)); }
