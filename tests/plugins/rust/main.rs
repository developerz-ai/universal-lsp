use axum::{routing::get, Router};
use std::env;

pub struct User {
    pub id: u64,
    name: String,
}

impl User {
    pub fn new(id: u64) -> Self {
        User { id, name: String::new() }
    }
}

async fn show_user() -> String {
    User::new(1).name
}

#[get("/health")]
async fn health() -> &'static str {
    "ok"
}

pub fn router() -> Router {
    Router::new().route("/users/:id", get(show_user))
}

fn main() {
    let port = env::var("PORT").unwrap_or_default();
    let build = env!("CARGO_PKG_VERSION");
    let _ = router();
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn shows_a_user() {
        show_user().await;
    }
}
