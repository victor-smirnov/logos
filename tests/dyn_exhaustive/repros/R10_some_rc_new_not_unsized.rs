#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};
trait Tr { fn get(&self) -> i64; }
struct S { n: i64 }
impl Tr for S { fn get(&self) -> i64 { return self.n; } }

fn main() { let o: Option<Rc<dyn Tr>> = Some(Rc::new(S { n: 1 })); println!("{}", o.unwrap().get()); }
