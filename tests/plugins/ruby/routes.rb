require "json"
require_relative "lib/user"

module Shop
  class User < ApplicationRecord
    self.table_name = "shop_users"
    include Comparable

    def self.find_by_email(email)
      where(email: email).first
    end

    def display_name
      name = full_name
      name.upcase
    end
  end
end

Rails.application.routes.draw do
  get "/users/:id", to: "users#show"
  post "users", to: "users#create"
end

api_key = ENV["API_KEY"]
region = ENV.fetch("AWS_REGION", "eu-west-1")

describe Shop::User do
  it "finds by email" do
    Shop::User.find_by_email("a@b.c")
  end
end
