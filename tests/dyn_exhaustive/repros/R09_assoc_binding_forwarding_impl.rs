#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { type Out; fn get(&self) -> Self::Out; }
struct S { n: i64 }
impl Tr for S { type Out = i64; fn get(&self) -> i64 { return self.n; } }
impl<T: Tr<Out = i64> + ?Sized> Tr for Box<T> { type Out = i64; fn get(&self) -> i64 { return (**self).get() + 1000; } }
fn g2<T: Tr<Out = i64>>(t: &T) -> i64 { return t.get(); }
fn main() { let b: Box<dyn Tr<Out = i64>> = Box::new(S { n: 1 }); println!("{}", g2(&b)); }
