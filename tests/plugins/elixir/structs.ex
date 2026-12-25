defmodule User do
  defstruct name: "", age: 0

  def older(%User{} = u), do: %{u | age: u.age + 1}

  def new(n), do: %User{name: n}
end

defmodule Failure do
  defexception [:message, :code]

  def raises(code), do: %Failure{message: "failed", code: code}
end

defmodule Invalid do
  defexception message: "invalid", field: nil

  def invalid(field), do: %Invalid{message: "bad", field: field}
end

defmodule Mixed do
  defstruct [:id, name: "", age: 0]
  defexception [:message, code: 1]
end
