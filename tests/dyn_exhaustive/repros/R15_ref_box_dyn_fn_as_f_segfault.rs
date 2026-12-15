#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn g2<F: Fn(i64) -> i64>(t: F) { println!("g2 {}", t(3)); }
fn main() {
    let h: Box<dyn Fn(i64) -> i64> = Box::new(move |x: i64| -> i64 { return x + 1; });
    g2(&h);
}
