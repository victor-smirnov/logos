#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn main() { let a = 1i64; let r = Rc::new(move |x: i64| -> i64 { return x + a; }) as Rc<dyn Fn(i64) -> i64>; println!("ok"); }
