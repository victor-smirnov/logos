#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn main() {
    let a = 1i64; let b = 2i64;
    let c1 = move |x: i64| -> i64 { return x + a; };
    let c2 = move |x: i64| -> i64 { return x + b; };
    let mut h: &dyn Fn(i64) -> i64 = &c1;
    let old = std::mem::replace(&mut h, &c2);
    println!("{} {}", old(10), h(10));
}
