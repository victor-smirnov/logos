#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
fn main() {
    let a = 1i64;
    let h: Rc<dyn Fn(i64) -> i64> = Rc::new(move |x: i64| -> i64 { return x + a; });
    println!("{}", h(10));
}
