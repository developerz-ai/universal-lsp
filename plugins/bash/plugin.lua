-- The official Bash plugin (sh, bash, zsh scripts). Tier: syntax.
-- Reference: plugins/lua/plugin.lua, docs/plugins/authoring.md; every key:
-- docs/plugins/schema.md.
--
-- tags.scm is authored here (the grammar ships none): functions, and every
-- command as a call.
return {
  name = "bash",
  version = "0.1.0",
  engine = ">=1.0",
  description = "Shell scripts (sh, bash, zsh)",

  languages = {
    {
      id = "bash",
      extensions = { ".sh", ".bash", ".zsh" },
      filenames = { ".bashrc", ".bash_profile", ".bash_aliases", ".profile", ".zshrc" },
      shebangs = { "sh", "bash", "zsh", "dash" },
      aliases = { "sh", "shell", "zsh" },
    },
  },

  grammar = { official = "bash" },

  queries = {
    tags = "queries/tags.scm",
    facts = "queries/facts.scm",
    highlights = "queries/highlights.scm",
    folds = "queries/folds.scm",
    outline = "queries/outline.scm",
  },

  receivers = { unseen_names = "candidates" },

  -- `source x.sh` reads x.sh from the shell's working directory, which is by
  -- convention the script's own directory or the repository root. A sourced
  -- file's functions are all in scope.
  imports = {
    wildcard = true,
    resolvers = {
      { kind = "relative" },
      { kind = "rooted" },
    },
  },

  tests = {
    files = {
      "*_test.sh", "*_test.bash", "*.test.sh", "**/tests/**/test_*.sh", "**/test/**/test_*.sh",
    },
  },
}
