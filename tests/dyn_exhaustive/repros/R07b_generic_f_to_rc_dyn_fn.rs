#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn mk<F: Fn(i64) -> i64 + 'static>(f: F) -> Rc<dyn Fn(i64) -> i64> { return Rc::new(f); }
fn main() { let a = 1i64; let r = mk(move |x: i64| -> i64 { return x + a; }); println!("ok"); }
