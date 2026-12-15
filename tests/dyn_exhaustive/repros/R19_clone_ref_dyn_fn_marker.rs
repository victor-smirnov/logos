#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn main() {
    let a = 1i64;
    let c = move |x: i64| -> i64 { return x + a; };
    let h: &(dyn Fn(i64) -> i64 + Sync) = &c;
    let c2 = h.clone();
    println!("{}", c2(1));
}
