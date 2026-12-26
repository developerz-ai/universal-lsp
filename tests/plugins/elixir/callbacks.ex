# Who answers for a behaviour or a protocol, and a function named by its module.
defmodule Shop.Step do
  @callback run(item :: term(), opts :: keyword()) :: {:ok, term()}
  @callback name() :: atom()
  @macrocallback guard(term()) :: Macro.t()

  # No callback: a module that has one of the name overrides nothing.
  def limit(step), do: step
end

defprotocol Shop.Size do
  def of(value)
  def of(value, unit)
end

defimpl Shop.Size, for: [List, Map] do
  def of(value), do: Enum.count(value)
  def of(value, _unit), do: Enum.count(value)
end

defmodule Shop.Pack do
  @behaviour Shop.Step

  @impl true
  def run(item, opts \\ [])
  def run(nil, _opts), do: {:ok, nil}
  def run(item, _opts) when is_list(item), do: {:ok, Shop.Size.of(item)}

  @impl true
  def name, do: :pack

  def limit(step), do: step

  # `run/3` is another function.
  def run(item, opts, _more), do: run(item, opts)
end

defmodule Shop.Ship do
  use Shop.Step
  alias Shop.Pack

  def run(item, _opts), do: {:ok, item}

  def attach do
    :telemetry.attach("ship", [:shop], &__MODULE__.on_event/4, nil)
    Task.start(__MODULE__, :run, [1, []])
    apply(Pack, :name, [])
    {Pack, :run, [2, []]}
    __MODULE__.on_event(1, 2, 3, 4)
  end

  def on_event(_, _, _, _), do: :ok
end
