-- The official HCL plugin; Terraform is this language (the engine has one
-- language id per grammar, so `.tf` is `hcl`). Level: T1+tags.
-- Labelled blocks are definitions, `var.x` / `local.x` / `module.x` /
-- `data.t.x` / `type_name.x` read them (queries/tags.scm; tags and highlights
-- authored here: the grammar ships no queries).
-- Reference: plugins/lua/plugin.lua; every key: docs/plugins/schema.md.
return {
  name = "hcl",
  version = "0.1.0",
  engine = ">=0.0",
  description = "HCL2: Terraform, OpenTofu, Packer, Nomad",

  languages = {
    {
      id = "hcl",
      extensions = { ".hcl", ".tf", ".tfvars" },
      aliases = { "terraform", "tf" },
    },
  },

  grammar = { official = "hcl" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  -- module "x" { source = "./modules/x" } names a directory: its
  -- conventional files stand for it. A registry or git source matches no file
  -- and stays unresolved. The form is an attribute of a `module` block,
  -- which neither `calls` nor `nodes` can name: queries/facts.scm states it.
  imports = {
    resolvers = {
      { kind = "relative", suffixes = { "/main.tf", "/variables.tf", "/outputs.tf" } },
    },
  },
}
