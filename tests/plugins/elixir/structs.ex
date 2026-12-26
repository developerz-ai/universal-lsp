# The keys of a struct are the fields of its module, and what each use of one says of it.
defmodule Shop.Money do
  @moduledoc "An amount."
  @enforce_keys [:amount]
  @type t :: %__MODULE__{amount: integer(), currency: String.t()}

  defstruct [
    :amount,
    # ISO 4217
    currency: "EUR",
    rounded?: false
  ]

  @spec new(integer()) :: t()
  def new(amount), do: %__MODULE__{amount: amount}

  def add(%__MODULE__{currency: c} = a, %__MODULE__{currency: c} = b) do
    %{a | amount: a.amount + b.amount}
  end

  # A function, which `money.currency` never is.
  def currency(money), do: money.currency
end

defmodule Shop.Declined do
  defexception message: "declined", code: 402
end

defmodule Shop.Payment do
  alias Shop.{Money, Declined}

  @enforce_keys [:id]
  defstruct @enforce_keys ++ [total: %Money{amount: 0}, "card number": nil]

  def pay(%__MODULE__{total: %Money{} = total} = payment, rate) do
    total = scale(total, rate)
    charge(payment.id, total.amount)
  rescue
    e in Declined -> {:error, e.code}
  end

  def settle(payments) do
    for %__MODULE__{} = p <- payments, p.total.amount > 0 do
      %__MODULE__{p | total: Money.new(0)}
    end
  end

  def largest(payments) do
    payments
    |> Enum.map(& &1.total)
    |> Enum.max_by(fn %Money{amount: amount} -> amount end)
  end

  def refund(money \\ %Money{amount: 1}) do
    case money do
      %Money{rounded?: true} = m -> m.amount
      other -> other.amount
    end
  end

  defp scale(%Money{amount: n} = m, rate), do: struct!(m, amount: n * rate)
  defp charge(_id, amount), do: raise(Declined, code: amount)
end
