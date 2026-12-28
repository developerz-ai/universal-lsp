# What Rails reads out of a name or a string: the class of an association, and where
# constants are autoloaded from.
class ApplicationRecord < ActiveRecord::Base
end

class Customer < ApplicationRecord
  has_many :orders, -> { order(:id) }, dependent: :destroy
  has_one :address
  has_and_belongs_to_many :categories
  has_many :lines, through: :orders
end

class Order < ApplicationRecord
  belongs_to :customer, optional: true
  belongs_to :seller, class_name: "Shop::Person"
  belongs_to :of, :class_name => '::Customer'
  belongs_to :owner, polymorphic: true
  belongs_to :agent, class_name: Shop::Person.name
  with_options class_name: "Shop::Person" do
    has_many :people
  end
  with_options dependent: :destroy do |order|
    has_many :addresses
    order.has_many :orders
  end
end

class Address < ApplicationRecord; end
class Category < ApplicationRecord; end
class Person < ApplicationRecord; end

module Shop
  class Person < ApplicationRecord
    has_many :orders
  end
end

module Billed
  included do
    belongs_to :customer
  end
end

class CustomerSerializer
  has_many :orders
end

class Application < Rails::Application
  config.autoload_lib(ignore: %w[assets tasks])
  config.autoload_paths << Rails.root.join("app", "extras")
  config.autoload_paths << Rails.root.join("extras").to_s
  config.eager_load_paths += %W[#{config.root}/more #{config.root}/most]
  config.autoload_once_paths.push("#{root}/once")
  config.autoload_paths += [root.join("two"), "three"]
  config.assets.paths << Rails.root.join("fonts")
end

ActiveSupport::Inflector.inflections(:en) do |inflect|
  inflect.acronym "HTTP"
end

gem "twilio-ruby", "~> 7"
gem 'ruby-openai'

# A framework runs `perform` for other words, and an action of a mailer on its class.
class SyncJob < ApplicationJob
  def perform(id)
    self.class.set(wait: 5).perform_later(id)
  end
end

class OrderMailer < ApplicationMailer
  def paid(order)
  end
end

class Checkout < ApplicationRecord
  belongs_to :order
  belongs_to :payer, class_name: "Customer"
  delegate :seller, :paid?, to: :order
  delegate :address, to: :payer, prefix: true, allow_nil: true
  delegate :name, to: :shop, prefix: :store, private: true

  def pay(job, ids)
    SyncJob.perform_async(id)
    SyncJob.set(queue: :low).perform_in(5, id)
    ActiveJob.perform_all_later(ids.map { |i| SyncJob.new(i) })
    job.perform_later
    OrderMailer.with(order: order).paid(order).deliver_later
    order.lines
  end
end

# A factory of FactoryBot or Fabrication makes an instance of a class, and a test is given it.
FactoryBot.define do
  factory :customer, aliases: [:client] do
    orders { [create(:order)] }
    factory :regular
  end
  factory :payer, class: "Shop::Person" do
    customer
  end
end
Fabricator(:buyer, from: Shop::Person)

describe "a sale" do
  let(:payer) { create(:payer, name: "Ada") }

  it "is paid" do
    sale = FactoryBot.build(:client)
    sale.lines
    payer.orders
    create_list(:customer, 2)
  end
end
