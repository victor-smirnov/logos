#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn mk<F: Fn(i64) -> i64>(f: &F) -> &dyn Fn(i64) -> i64 { return f; }
fn main() { let a = 1i64; let c = move |x: i64| -> i64 { return x + a; }; println!("{}", mk(&c)(1)); }
