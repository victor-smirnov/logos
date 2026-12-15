#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
struct W<'a> { h: &'a mut dyn FnMut(i64) -> i64, tag: i64 }
fn main() { let mut a = 1i64; let mut c = move |x: i64| -> i64 { a = a + 1; return x + a; }; let w = W { h: &mut c, tag: 0 }; println!("{}", (w.h)(1)); }
