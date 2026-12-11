import { assertEquals } from "@std/assert"
import { isPort, problems, sourcePrs } from "./port_credit.ts"

const template = (checked: boolean) => `
<!-- see https://github.com/cataclysmbn/Cataclysm-BN/pull/1 -->
- [${checked ? "x" : " "}] This PR ports someone else's contribution (e.g from DDA or other fork).
`

const source = {
  repo: "CleverRaven/Cataclysm-DDA",
  number: 80401,
  author: { login: "John-Candlebury", id: 5290912 },
  emails: ["johncandlebury@gmail.com"],
}

Deno.test("isPort() reads the title scope and the template checkbox", () => {
  assertEquals(isPort({ title: "feat(port): add a thing", body: "" }), true)
  assertEquals(isPort({ title: "fix(mods/Aftershock, port): add a thing", body: "" }), true)
  assertEquals(isPort({ title: "feat: add a thing", body: template(true) }), true)
  assertEquals(isPort({ title: "feat: add a thing", body: template(false) }), false)
  assertEquals(isPort({ title: "feat(mods/portal): add a thing", body: "" }), false)
})

Deno.test("sourcePrs() finds PR links of other repositories outside HTML comments", () => {
  assertEquals(
    sourcePrs({
      repo: "cataclysmbn/Cataclysm-BN",
      texts: [
        template(true),
        "port of https://github.com/CleverRaven/Cataclysm-DDA/pull/80401 and CleverRaven/Cataclysm-DDA#86485",
        "see cataclysmbn/Cataclysm-BN#11103 and CleverRaven/Cataclysm-DDA#80401",
      ],
    }),
    [{ repo: "CleverRaven/Cataclysm-DDA", number: 80401 }, {
      repo: "CleverRaven/Cataclysm-DDA",
      number: 86485,
    }],
  )
})

Deno.test("problems() is empty for a PR that is not a port", () => {
  assertEquals(problems({ title: "feat: add a thing", body: "", messages: [], sources: [] }), [])
})

Deno.test("problems() asks for the scope and source links of an unlinked port", () => {
  assertEquals(
    problems({ title: "feat: add a thing", body: template(true), messages: [], sources: [] }),
    [
      "Add `port` to the scope of the PR title, e.g. `feat(port): ...`.",
      "Link the original PR(s) in the description, e.g. `https://github.com/CleverRaven/Cataclysm-DDA/pull/12345`.",
    ],
  )
})

/// A suggestion commit from a reviewer adds a Co-authored-by trailer for the reviewer.
/// That trailer does not credit the author of the source PR.
Deno.test("problems() asks for a Co-authored-by trailer for an uncredited source author", () => {
  const messages = ["feat: add a thing\n\nCo-authored-by: WishDuck <github@example.com>"]
  assertEquals(
    problems({ title: "feat(port): add a thing", body: "", messages, sources: [source] }),
    [
      "Credit `John-Candlebury` for CleverRaven/Cataclysm-DDA#80401: add `Co-authored-by: John-Candlebury <5290912+John-Candlebury@users.noreply.github.com>` to a commit message.",
    ],
  )
})

Deno.test("problems() accepts a trailer with the source author's login, noreply or commit email", () => {
  for (
    const trailer of [
      "Co-authored-by: John-Candlebury <5290912+John-Candlebury@users.noreply.github.com>",
      "Co-authored-by: John Candlebury <JohnCandlebury@gmail.com>",
      "co-authored-by: john-candlebury <someone@example.com>",
    ]
  ) {
    const messages = [`feat(port): add a thing\n\n${trailer}`]
    assertEquals(
      problems({ title: "feat(port): add a thing", body: "", messages, sources: [source] }),
      [],
      trailer,
    )
  }
})
