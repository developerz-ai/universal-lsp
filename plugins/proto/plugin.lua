-- The official Protocol Buffers plugin. Tier: syntax.
-- Messages are classes, enums types, services interfaces, rpcs methods
-- (queries/tags.scm, from the grammar's own, adapted to the vocabulary).
-- Reference: plugins/lua/plugin.lua; every key: docs/plugins/schema.md.
return {
  name = "proto",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Protocol Buffers (proto2, proto3)",

  languages = {
    { id = "proto", extensions = { ".proto" }, aliases = { "protobuf" } },
  },

  grammar = { official = "proto" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  -- `package shop.v1;`
  reopened = { kinds = { "module" }, package_files = { "buf.yaml" } },

  -- import "a/b.proto" is a path from a proto root (protoc -I), not from the
  -- importing file.
  imports = {
    resolvers = {
      { kind = "rooted", roots = { "", "proto/", "protos/", "src/" } },
    },
  },
}
