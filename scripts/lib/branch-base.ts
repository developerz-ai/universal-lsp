/**
 * Were all runs of a branch over one base? A pull request's run checks out its head merged into
 * its base, and runs the ci.yml of that merge, so a second pull request from the same branch
 * into a branch of anybody's making has runs of the very same commits with other code in them.
 * GitHub names such a run by its head alone: `pull_requests` of a run is every pull request that
 * is open on the branch now, "not necessarily" the one that triggered it (its REST schema), and a
 * closed one is in no run's list. So the branch is asked, not the run: a run of it can be told
 * from no other unless every pull request there was from it, open or closed, went into the same
 * base and never changed it. Of the first 213 pull requests here 20 had, each one stacked on
 * another until that merged; no other branch went into two bases.
 */

/** A GraphQL query of GitHub's; throws when it does not answer. */
export type Graph = (query: string, variables: Record<string, string>) => Promise<unknown>;

export interface BranchPull {
  number: number;
  /** Of the repository `repo`, where forks may have a branch of the same name. */
  branch: string;
  repository: number;
  base: string;
}

const QUERY = `query($owner: String!, $name: String!, $branch: String!) {
  repository(owner: $owner, name: $name) {
    pullRequests(headRefName: $branch, first: 100) {
      totalCount
      nodes {
        number
        baseRefName
        headRepository { databaseId }
        timelineItems(itemTypes: [BASE_REF_CHANGED_EVENT, AUTOMATIC_BASE_CHANGE_SUCCEEDED_EVENT]) {
          filteredCount
        }
      }
    }
  }
}`;

interface Answer {
  data: {
    repository: {
      pullRequests: {
        totalCount: number;
        nodes: Array<{
          number: number;
          baseRefName: string;
          headRepository: { databaseId: number } | null;
          timelineItems: { filteredCount: number };
        }>;
      };
    };
  };
}

/** True only when the answer is whole and has `pull` itself in it. */
export async function onlyEverInto(graph: Graph, repo: string, pull: BranchPull): Promise<boolean> {
  const [owner = '', name = ''] = repo.split('/');
  const { data } = (await graph(QUERY, { owner, name, branch: pull.branch })) as Answer;
  const { totalCount, nodes } = data.repository.pullRequests;
  const own = nodes.filter((node) => node.headRepository?.databaseId === pull.repository);
  return (
    totalCount === nodes.length &&
    own.some((node) => node.number === pull.number) &&
    own.every((node) => node.baseRefName === pull.base && node.timelineItems.filteredCount === 0)
  );
}
