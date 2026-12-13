-- The official Dockerfile plugin. Level: T1+tags.
-- Build stages are sections, ARG/ENV names are variables (queries/tags.scm,
-- authored here: the grammar ships no tags.scm). ENV names are also
-- `env_var` literals, so `os.getenv("PORT")` elsewhere can link to them.
-- RUN bodies are not injected as bash: the grammar splits a continued command
-- into one fragment per line. Reference: plugins/lua/plugin.lua; every key:
-- docs/plugins/schema.md.
return {
  name = "dockerfile",
  version = "0.1.0",
  engine = ">=0.0",
  description = "Dockerfile / Containerfile",

  languages = {
    {
      id = "dockerfile",
      extensions = { ".dockerfile" },
      filenames = { "Dockerfile", "Containerfile" },
      aliases = { "docker", "containerfile" },
    },
  },

  grammar = { official = "dockerfile" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "module" },
}
