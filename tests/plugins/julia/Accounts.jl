module Accounts

using Printf
import Base: show

include("repo.jl")

export Account, greet, region

const DEFAULT_REGION = "eu"

abstract type Describable end

struct Account <: Describable
    id::Int
    name::String
end

mutable struct Counter
    count::Int
end

display_name(account::Account) = "hi " * account.name

function greet(account::Account)
    return uppercase(display_name(account))
end

function region()
    return get(ENV, "SHOP_REGION", DEFAULT_REGION)
end

function Base.show(io::IO, account::Account)
    @printf(io, "%s", greet(account))
end

macro traced(expr)
    return esc(expr)
end

function find_account(id::Int)
    row = Repo.find_by_id(id)
    return Account(row.id, row.name)
end

end # module
