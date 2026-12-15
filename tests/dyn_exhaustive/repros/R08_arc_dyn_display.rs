#![allow(warnings)]
use std::rc::Rc;
use std::sync::Arc;
use std::fmt::{Display, Debug, Formatter, Error};

fn main() { let a: Arc<dyn Display> = Arc::new(5i64); println!("{}", a); }
