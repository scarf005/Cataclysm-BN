/**
 * Request changes on a pull request that ports work from another repository
 * if it lacks the `port` title scope, links to the source PRs, or a `Co-authored-by` trailer for each source PR author.
 *
 * `.github/workflows/port-credit.yml` runs this script from the base branch. No code from the pull request runs.
 */

export type SourcePr = { repo: string; number: number }
export type Source = SourcePr & { author: { login: string; id: number }; emails: string[] }

const MARKER = "<!-- port-credit -->"
const GUIDE =
  "https://docs.cataclysmbn.org/contribute/changelog_guidelines/#port%3A-ports-from-dda-or-other-forks"

const stripComments = (text: string) => text.replace(/<!--[\s\S]*?-->/g, "")

export const isPort = ({ title, body }: { title: string; body: string }) =>
  (/^\w+\(([^)]*)\)!?:/.exec(title)?.[1].split(",").some((s) => s.trim() === "port") ?? false) ||
  /^\s*-\s*\[x\]\s*This PR ports/im.test(stripComments(body))

export const sourcePrs = ({ repo, texts }: { repo: string; texts: string[] }): SourcePr[] => {
  const pattern =
    /github\.com\/([\w.-]+\/[\w.-]+)\/pull\/(\d+)|(?<![\w/.-])([\w.-]+\/[\w.-]+)#(\d+)/g
  const found = new Map<string, SourcePr>()
  for (const match of texts.map(stripComments).join("\n").matchAll(pattern)) {
    const source = { repo: match[1] ?? match[3], number: Number(match[2] ?? match[4]) }
    if (source.repo.toLowerCase() === repo.toLowerCase()) continue
    found.set(`${source.repo.toLowerCase()}#${source.number}`, source)
  }
  return [...found.values()]
}

const coAuthors = (messages: string[]) =>
  [...messages.join("\n").matchAll(/^Co-authored-by:\s*(.*?)\s*<([^>]*)>/gim)]
    .map(([, name, email]) => ({ name: name.toLowerCase(), email: email.toLowerCase() }))

const noreply = ({ login, id }: Source["author"]) => `${id}+${login}@users.noreply.github.com`

export const problems = (
  { title, body, messages, sources }: {
    title: string
    body: string
    messages: string[]
    sources: Source[]
  },
): string[] => {
  if (!isPort({ title, body })) return []
  const found: string[] = []
  if (!isPort({ title, body: "" })) {
    found.push("Add `port` to the scope of the PR title, e.g. `feat(port): ...`.")
  }
  if (sources.length === 0) {
    found.push(
      "Link the original PR(s) in the description, e.g. `https://github.com/CleverRaven/Cataclysm-DDA/pull/12345`.",
    )
  }
  const trailers = coAuthors(messages)
  for (const { repo, number, author, emails } of sources) {
    const login = author.login.toLowerCase()
    const known = new Set([
      noreply(author).toLowerCase(),
      `${login}@users.noreply.github.com`,
      ...emails.map((e) => e.toLowerCase()),
    ])
    if (trailers.some(({ name, email }) => name === login || known.has(email))) continue
    found.push(
      `Credit \`${author.login}\` for ${repo}#${number}: add \`Co-authored-by: ${author.login} <${
        noreply(author)
      }>\` to a commit message.`,
    )
  }
  return found
}

const api = async (path: string, init: RequestInit = {}) => {
  const response = await fetch(`https://api.github.com/${path}`, {
    ...init,
    headers: {
      Authorization: `Bearer ${Deno.env.get("GITHUB_TOKEN")}`,
      Accept: "application/vnd.github+json",
    },
  })
  if (!response.ok) {
    throw new Error(`${init.method ?? "GET"} ${path}: ${response.status} ${await response.text()}`)
  }
  return response.json()
}

/** Fetch the author of a source PR and the emails of their commits in it. Return `undefined` if the PR cannot be read. */
const fetchSource = async (source: SourcePr): Promise<Source | undefined> => {
  try {
    const pr = await api(`repos/${source.repo}/pulls/${source.number}`)
    const commits: { author: { login: string } | null; commit: { author: { email: string } } }[] =
      await api(
        `repos/${source.repo}/pulls/${source.number}/commits?per_page=100`,
      )
    const emails = commits.filter((c) => c.author?.login === pr.user.login).map((c) =>
      c.commit.author.email
    )
    return { ...source, author: { login: pr.user.login, id: pr.user.id }, emails }
  } catch (error) {
    console.warn(`skipping ${source.repo}#${source.number}: ${error}`)
  }
}

const main = async () => {
  const repo = Deno.env.get("GITHUB_REPOSITORY")!
  const event = JSON.parse(await Deno.readTextFile(Deno.env.get("GITHUB_EVENT_PATH")!))
  const pulls = `repos/${repo}/pulls/${event.pull_request.number}`
  const pr = await api(pulls)
  const body: string = pr.body ?? ""
  const messages = (await api(`${pulls}/commits?per_page=100`) as { commit: { message: string } }[])
    .map((c) => c.commit.message)
  const sources = isPort({ title: pr.title, body })
    ? (await Promise.all(sourcePrs({ repo, texts: [body, ...messages] }).map(fetchSource)))
      .filter((s): s is Source => s !== undefined)
    : []
  const found = problems({ title: pr.title, body, messages, sources })
  console.log(found.length ? found.join("\n") : "no port credit problems")

  const requested = (await api(`${pulls}/reviews?per_page=100`) as {
    id: number
    state: string
    body: string
    user: { login: string }
  }[]).filter((r) =>
    r.user.login === "github-actions[bot]" && r.state === "CHANGES_REQUESTED" &&
    r.body.startsWith(MARKER)
  )
  if (found.length === 0) {
    for (const { id } of requested) {
      await api(`${pulls}/reviews/${id}/dismissals`, {
        method: "PUT",
        body: JSON.stringify({ message: "The port credit problems are fixed.", event: "DISMISS" }),
      })
    }
    return
  }
  const review = [
    MARKER,
    `This PR ports work from someone else. [Credit the original authors](${GUIDE}):`,
    "",
    ...found.map((p) => `- ${p}`),
  ].join("\n")
  if (requested.at(-1)?.body === review) return
  await api(`${pulls}/reviews`, {
    method: "POST",
    body: JSON.stringify({ event: "REQUEST_CHANGES", body: review }),
  })
}

if (import.meta.main) await main()
