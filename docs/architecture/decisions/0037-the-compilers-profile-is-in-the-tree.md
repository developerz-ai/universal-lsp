# 0037. The profile that the compiler gets for the release binary is in the tree

**Status:** Accepted

## Context

A compiler that knows how a program runs lays out its hot paths, inlines what is called often and leaves
the rest small. clang takes that as a profile: counts, taken from a binary that counts while it works. For
ulsp it is 15 to 20 % less CPU for an index of projects that the profile never saw, and a smaller binary
([measured](../../engine/performance.md#measured-a-profile-for-the-compiler-2026-12-30)). The counts have to
come from somewhere at each release build.

## Decision

- **Three files in `cmake/profiles/`**, one for each system, about 1.2 MB each, taken by one command
  ([how and when](../../engine/releasing.md#the-profile)). Go does the same with `default.pgo`.
- **One for each system and not one for all.** Names of the standard library's types are in our functions'
  names, and Linux and macOS share a third of them; Windows mangles all of them another way. The two CPUs of
  a system share one: the functions and their hashes are the same but for vector code and the sign of `char`.
- **The whole profile**, with the 15,656 of 27,269 functions that never ran. Without them (`--sparse`) the
  file is half as large, and the binary is 99.7 MB and not 94.1: of a function that is missing the compiler
  knows nothing and makes it fast, of one with a count of zero it knows that it is cold and makes it small.
- **A missing profile is an error**, and a misfit too. The build asks the compiler which hot functions find
  their counts (`scripts/release/profile-fit.ts`) and is red under 60 %.
- **Only the binary that ships has one.** The trees that are measured (`perf`, `bench`, `micro`) compare a
  change with what was before it. With a profile they would show how far the code has moved from the profile.

## Consequences

- A release is the same bytes for the same source and profile. Nothing is measured while it is built.
- An old profile is never wrong, only less good: a function that changed is compiled as if it had none. So
  it is refreshed for a release that changed hot code, and not with every pull request.
- A binary file that nobody can review is in the tree. What it can do is little: it holds names and counts,
  and moves code without changing what it computes. It is made on a public runner, and its run says
  from which commit.
- Each refresh adds 4 MB to the repository for good.
- A static function is known by the path of its file: a build elsewhere than in `/src` or a runner's
  checkout gets less from it, and says so.

## Alternatives rejected

- **Count in each release build**: twice the build and the work on top, on each of five systems, and two
  builds of one commit would differ, for no two runs count the same.
- **Fetch it at build time**, as the third-party sources are: one more place that has to be there in ten
  years, and a pin in the tree all the same.
- **A sampled profile** (`perf`, AutoFDO): needs hardware counters, which hosted runners do not give, and
  has no way for macOS and Windows.
- **BOLT**, which lays out the finished binary: Linux alone, and another tool in the release.
