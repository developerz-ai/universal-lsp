use my_app::{total, twice};

#[test]
fn totals() {
    let twice = twice();
    assert_eq!(total(), twice);
}
