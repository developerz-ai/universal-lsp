# Everyday Elixir: every form a definition, an import or a use takes.
defmodule Shop.Shape do
  @moduledoc "A shape."
  @callback area(t()) :: float()
  @callback name() :: String.t()
  @optional_callbacks name: 0
  @type t :: %__MODULE__{side: float(), name: String.t()}
  @typep internal :: {:ok, t()}
  @opaque token :: reference()

  defstruct side: 0.0, name: "shape"
end

defprotocol Shop.Area do
  @doc "The area of a shape."
  @spec area(t) :: float()
  def area(shape)
  def scale(shape, factor)
end

defimpl Shop.Area, for: Shop.Shape do
  def area(%{side: side}), do: side * side
  def scale(shape, factor), do: %{shape | side: shape.side * factor}
end

defmodule Shop.Error do
  defexception [:message, code: 500]

  @impl true
  def exception(opts), do: %__MODULE__{message: Keyword.get(opts, :message)}
end

defmodule Shop.Macros do
  defmacro unless_nil(value, do: block) do
    quote do
      if unquote(value) != nil, do: unquote(block)
    end
  end

  defmacrop private_macro(x), do: x

  defguard is_side(value) when is_number(value) and value >= 0
  defguardp is_small(value) when value < 10

  defmacro __using__(opts) do
    quote do
      import Shop.Macros
      @behaviour Shop.Shape
      @limit unquote(opts[:limit] || 8)
    end
  end
end

defmodule Shop.Store do
  use GenServer, restart: :transient
  use Shop.Macros, limit: 4
  import Shop.Macros, only: [unless_nil: 2]
  import Enum, except: [map: 2]
  alias Shop.{Shape, Area}
  alias Shop.Error, as: Err
  alias __MODULE__.Entry
  require Logger

  @behaviour Shop.Shape
  @limit 8
  @names ~w(square circle)a
  @external_resource "priv/shapes.json"

  defmodule Entry do
    @enforce_keys [:id]
    defstruct [:id, :shape, tags: []]
  end

  defdelegate size(store), to: Map
  defdelegate fetch!(store, id), to: Map, as: :fetch!

  def start_link(opts \\ []), do: GenServer.start_link(__MODULE__, opts, name: __MODULE__)

  @impl GenServer
  def init(opts) do
    {:ok, Map.new(opts)}
  end

  @impl true
  def handle_call({:get, id}, _from, state) when is_integer(id) do
    {:reply, Map.get(state, id), state}
  end

  def handle_call(:all, _from, state), do: {:reply, state, state}

  @spec total([Shape.t()], keyword()) :: float()
  def total(shapes, opts \\ [])
  def total([], _opts), do: 0.0

  def total(shapes, opts) when is_list(shapes) do
    scale = Keyword.get(opts, :scale, 1.0)
    double = fn v -> v * 2 end
    add = &(&1 + &2)

    shapes
    |> Enum.map(&Area.area/1)
    |> Enum.map(fn area -> double.(area) * scale end)
    |> Enum.reduce(0.0, add)
  end

  def load(id) do
    with {:ok, entry} <- fetch(id),
         %Entry{shape: shape} <- entry do
      unless_nil shape do
        Logger.info("loaded #{id}")
      end
    else
      :error -> raise Err, message: "missing"
    end
  rescue
    error in [ArgumentError] -> reraise error, __STACKTRACE__
  end

  defp fetch(id) do
    case GenServer.call(__MODULE__, {:get, id}) do
      nil -> :error
      %Entry{} = entry -> {:ok, entry}
    end
  end

  defp names, do: for(name <- @names, name != :circle, do: name)

  def unquote(:dynamic)(arg), do: arg

  for kind <- [:square, :circle] do
    def kind?(unquote(kind)), do: true
  end
end

defmodule Shop.Lookup do
  @callback fetch(key) :: key when key: term()
  @macrocallback expand(ast) :: ast when ast: Macro.t()
end
