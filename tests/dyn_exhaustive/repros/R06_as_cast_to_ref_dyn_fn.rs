#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn main() { let a = 1i64; let c = move |x: i64| -> i64 { return x + a; }; let h = &c as &dyn Fn(i64) -> i64; println!("{}", h(1)); }
