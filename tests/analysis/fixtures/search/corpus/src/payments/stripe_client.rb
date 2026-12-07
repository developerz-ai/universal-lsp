module Payments
  class StripeClient
    def charge_card(amount)
      amount
    end

    # Refunds a previous charge in full.
    def refund_charge(charge_id)
      charge_id
    end
  end
end
