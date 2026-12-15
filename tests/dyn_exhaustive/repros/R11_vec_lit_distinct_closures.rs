#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn main() { let a = 1i64; let b = 2i64;
    let v: Vec<Box<dyn Fn(i64) -> i64>> = vec![Box::new(move |x: i64| -> i64 { return x + a; }), Box::new(move |x: i64| -> i64 { return x + b; })];
    println!("{}", v[1](1)); }
