#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn main() { let a = 1i64; let c = move |x: i64| -> i64 { return x + a; }; let h: &(dyn Fn(i64) -> i64 + Send) = &c; println!("{}", (h)(1)); let b: Box<dyn Fn(i64) -> i64> = Box::new(c); let r = &b; println!("{}", (r)(1)); println!("{}", r(1)); }
