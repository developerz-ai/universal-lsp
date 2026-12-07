open Printf

(** An account in the shop. *)
type account = {
  id : int;
  name : string;
}

type region =
  | Eu
  | Us of string

exception Not_found_account of int

module type Describable = sig
  type t

  val describe : t -> string
end

let default_region = "eu"

let display_name account = "hi " ^ account.name

(** Greets an account by name. *)
let greet account = String.uppercase_ascii (display_name account)

let region () =
  match Sys.getenv_opt "SHOP_REGION" with
  | Some "us" -> Us "east"
  | _ -> Eu

module Directory = struct
  let table : (int, account) Hashtbl.t = Hashtbl.create 16

  let add account = Hashtbl.replace table account.id account

  let find id =
    match Hashtbl.find_opt table id with
    | Some account -> account
    | None -> raise (Not_found_account id)
end

class counter =
  object
    val mutable count = 0

    method next =
      count <- count + 1;
      count
  end

let () =
  Directory.add { id = 1; name = "ada" };
  printf "%s\n" (greet (Directory.find 1))
