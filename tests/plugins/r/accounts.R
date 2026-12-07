library(stringr)
source("R/repo.R")

default_region <- "eu"

new_account <- function(id, name) {
  structure(list(id = id, name = name), class = "account")
}

display_name <- function(account) {
  paste("hi", account$name)
}

greet <- function(account) {
  str_to_upper(display_name(account))
}

region = function() {
  value <- Sys.getenv("SHOP_REGION")
  if (nzchar(value)) value else default_region
}

print.account <- function(x, ...) {
  cat(greet(x), "\n")
  invisible(x)
}

find_account <- function(id) {
  row <- repo::find_by_id(id)
  new_account(row$id, row$name)
}

test_that("greet upcases the name", {
  account <- new_account(1, "ada")
  expect_equal(greet(account), "HI ADA")
})
