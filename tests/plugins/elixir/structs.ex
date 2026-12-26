defmodule User do
  defstruct name: "", age: 0

  def older(%User{} = u), do: %{u | age: 1}
  def age(%User{} = u), do: u.age
  def first(%User{} = u, %Mixed{} = o), do: u.age
  def second(%User{} = u, %Mixed{} = o), do: o.age
  def update_first(%User{} = u, %Mixed{} = o), do: %{u | age: 1}
  def unknown(u, %Mixed{} = o), do: %{u | age: 1}
  def unrelated(u), do: {%Mixed{}, u.age}
  def reversed(u = %User{}), do: u.age
  def guarded(%User{} = u) when is_map(u), do: %{u | age: 1}
  def rebound(%User{} = u) do
    u = %Mixed{}
    u.age
  end
  def shadowed(%User{} = u), do: Enum.map([], fn u -> u.age end)
  def nested(n), do: %User{name: %{name: n}}
  def conflicting(%User{} = u, %{__struct__: Mixed} = u), do: u.age

  def new(n), do: %User{name: n}
  def both(n), do: {%User{name: n}, %Mixed{name: n}}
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
