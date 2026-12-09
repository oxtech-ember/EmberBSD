# Change EmberBSD

Use this procedure for shared kernel fixes, board ports, boot changes, and documentation.
It applies to every contributor, including maintainers and the project owner.
An AI assistant follows the same acceptance requirements as a human developer.

A personal patch can remain local. Follow the preparation and validation steps.
Publication is required only when you submit it as a shared contribution.

## 1. Select the owner

| Change | Accepting repository |
| --- | --- |
| Kernel, drivers, OS boot or firmware integration | [EmberBSD](https://github.com/oxtech-ember/EmberBSD) |
| Cross-project architecture, module explanations or configuration overview | [Developer Guide](https://github.com/oxtech-ember/EmberBSD-Docs) |
| Hardware profiles, SoCs, loader requirements and scoped support | [DevBoards](https://github.com/oxtech-ember/EmberBSD-DevBoards) |
| Shared host builds, sysroots and release publication | [SDK](https://github.com/oxtech-ember/EmberBSD-SDK) |
| Third-party recipes, portability patches or shared toolchains | [EmberBSD-Ports](https://github.com/oxtech-ember/EmberBSD-Ports) |
| Agent task flow, model/MCP adapters and agent-local tools | [EmberBSD-Spark](https://github.com/oxtech-ember/EmberBSD-Spark) |
| Applications and standalone demonstrations | [EmberBSD-Examples](https://github.com/oxtech-ember/EmberBSD-Examples) |
| Planned application interfaces or execution contracts | [SDK](https://github.com/oxtech-ember/EmberBSD-SDK) / [Runtime](https://github.com/oxtech-ember/EmberBSD-Runtime); verify that the required implementation exists |
| Developer skills, client adapters and plugin packaging | [Ember-Agent-Skills](https://github.com/oxtech-ember/Ember-Agent-Skills) |
| Device-operation and personal-change skills | [EmberBSD-User-Skills](https://github.com/oxtech-ember/EmberBSD-User-Skills) |

Use the accepting repository's current instructions and license.
Follow [documentation ownership](#documentation-ownership). Keep hardware matrices and scoped evidence in their canonical owner documents; link them here.
Keep a shared library fix in Ports rather than each application.
Split changes across owners and state the required commits or interface between them.
SDK and Runtime names do not establish released APIs.

### Documentation ownership

Read the [Developer Guide's documentation map and migration rules](https://github.com/oxtech-ember/EmberBSD-Docs/blob/main/development/README.md#documentation-ownership)
for ownership and moves. Keep exact software contracts and checks beside the subsystem that implements them.
The root README provides navigation; it does not duplicate guides or hardware catalogs.

In this source tree, `ember/boot` holds consumed boot assets, `ember/image` holds
OS root assembly and startup integration, and `ember/firmware` holds firmware
adaptations and their build contract. `ember/tools` and `ember/tests` contain
OS-specific tools and checks. Shared SDK orchestration and standalone applications
belong to their own repositories. `ember/source.json` and `ember/patches` retain
adaptation provenance; the patches are already applied, not a second implementation.
Kernel configurations remain in `sys/arch/*/conf`.

The inherited `doc/` files are source-tree build, import and historical metadata.
For example, `doc/Makefile` regenerates `BUILDING` from `BUILDING.mdoc`, distribution
logic reads release changes, and code refers to `HACKS`. These stay with their
consumers; the public conceptual guide lives in EmberBSD-Docs.

## 2. Describe the change before implementation

Search the accepting repository's existing pull requests and its enabled discussion channels.
Use its issue tracker when issues are enabled. EmberBSD currently has issues disabled.
For a new board, substantial feature or interface change in this repository, open a
draft pull request with a short public proposal in its description.
Include the fields below and state that implementation and hardware acceptance are pending.
Discuss its scope and acceptance scenario before implementation.
Keep internal task cards, coordination plans and personal data outside the public proposal.
A small repair can put the same information directly in its pull request.

Record these fields in the change description:

| Field | Required content |
| --- | --- |
| Problem and expected result | Reproduction steps, current result, and the intended observable behavior |
| Scope | Owner, affected paths/interfaces, and excluded work |
| Baseline | Full source commit; relevant dependency and firmware versions |
| Target | Host, architecture, kernel configuration; board model/revision when applicable |
| Acceptance | Checks, expected outputs, comparison baseline, and required execution platform |
| Integration | Dependencies on other changes; agreed source or artifact contract |
| Recovery | How to return a test device to its accepted state before deployment |

For a board, use [the board-change worksheet](ember/development/board-change.md).
For kernel work, use [the kernel guide](ember/development/kernel.md).
Label proposals as proposed and source-only changes as implemented. Claim tested support only for the scenario established by the recorded evidence.

## 3. Prepare an isolated revision

Inspect the checkout before changing it. Run these commands from the repository root:

```sh
git status --short
git branch --show-current
git fetch origin
git log -1 --format='%H %s' origin/main
git worktree list
```

Preserve existing local changes, commits, and the selected branch of a shared checkout.
Set `worktree` to a new directory outside the source checkout.
Set `branch` to your own unused topic name:

```sh
worktree=/absolute/new-worktree
branch=change/my-fix
git worktree add -b "$branch" "$worktree" origin/main
cd "$worktree"
git rev-parse HEAD
```

Record that full baseline commit in the change description.
Fetch again before integration. Inspect new changes before merging them into your topic.
Never reset or overwrite another contributor's work.

Parallel boot work is not a dependency merely because it exists.
Identify the exact loader, firmware, image layout, and kernel handoff you need.
Use the accepted baseline unless a reviewed dependency requires another revision.
Keep an unmerged loader change separate and label any combined test accordingly.

## 4. Implement and verify

Keep each commit focused on one change. Write public code and prose in English.
Use Conventional Commits and NetBSD KNF for kernel C.
Preserve copyright, licenses, upstream identifiers, and imported revisions.
Disclose AI assistance and the origin of adaptations.
Do not copy GPL implementation into BSD source without a compatible license.

### Regression tests

This section is the one owner of the regression test rule; skills link here.
For a logic or behavior repair, reproduce the failure before the fix.
Add a causal regression test that checks the actual cause and passes after the fix.
A trivial fix needs no regression test: step order, typos, paths, and similar mechanical corrections.
Such tests cost time and add no value.
For a new feature, test its success, failure, and cleanup paths.
For a port, test the build, boot integration, and the claimed device scenario.
For prose-only changes, validate the documentation links and commands. Select build checks only for changed build inputs or behavior.

### Build evidence

Build from a clean commit. Record the [input key](https://github.com/oxtech-ember/EmberBSD-SDK/blob/main/docs/input-keys.md), commands, and artifact hashes.
The key contains the Git tree hash, compiler key, configuration, ABI, and target.
Reuse an output when its key matches; a different key or a dirty worktree means a new build.
Use the existing Git hash or input key to identify unchanged inputs and reuse their recorded checks.
Run relevant shared-path regressions on an existing configuration.
Keep kernel, modules, firmware and userland compatible.
Never accept leftover artifacts after a failed build.

### Source and memory analysis

This section is the one owner of analysis rules; skills and procedures link here.
Analyze C/C++ changes: the changed sources and tests, and the users of a changed shared header or ABI.

- Run Cppcheck and Clang Static Analyzer with the actual target headers, macros, ABI, and compile options.
  Prefer a compilation database. Check analyzer support in the selected compiler version.
- Add GCC `-fanalyzer` only for code built with an explicit GCC platform profile.
- For a port, compare the pinned upstream source with the patched source. Separate inherited findings from new ones.
- Run Valgrind Memcheck on executable contracts when memory ownership, resources, or external input handling change.
  Leaks and uninitialized values must fail the run.
- Where Valgrind is unavailable, name the substitute sanitizers or kernel diagnostics and their scope.
- Fix confirmed defects with a regression. Record the owner of each unresolved inherited finding.
- Keep diagnostic categories enabled. Explain each narrowly targeted suppression.
- Record tool versions, commands, scope, findings, and untested paths.

Analysis supplements runtime and hardware acceptance; it does not replace them.
Valgrind cannot directly validate a running kernel or device DMA.
See [kernel validation](ember/development/kernel.md#validate-the-change) for these boundaries.

Tool references: [Cppcheck](https://cppcheck.sourceforge.io/manual.html),
[GCC analyzer](https://gcc.gnu.org/onlinedocs/gcc/Static-Analyzer-Options.html),
[Clang analyzer](https://clang.llvm.org/docs/ClangStaticAnalyzer.html),
and [Valgrind platforms](https://valgrind.org/info/platforms.html).

### Evidence levels

| Evidence | What it establishes |
| --- | --- |
| Source inspection | Code and integration paths exist |
| Build | Named inputs produce the recorded artifacts |
| Software contract | The stated behavior passes in the test model |
| VM | The named guest scenario executes |
| Physical device | The stated function works on that model, firmware and configuration |
| Sustained operation | The recorded workload runs for the stated duration |

Report each executed check, its result, and each missing check explicitly.
Keep secrets, private addresses, full personal logs, and personalized images out of public material.

## 5. Review and integrate

Prepare a focused change description using [the PR template](.github/PULL_REQUEST_TEMPLATE.md).
Provide the tested full commit, commands, results, evidence limits, and provenance.
For an external contribution, publish your topic to your fork and open a PR.
Select the accepting repository and `main` base explicitly.
Send an EmberBSD fork fix to the EmberBSD accepting repository.

Maintainers can keep topic branches local until a PR, shared work, or server CI requires publication.
Where protection permits direct integration, the same checks and review rule still apply.
Direct push permission does not waive acceptance, including for the project owner.
Push only the intended branch. Never use force-push to overwrite someone else's work.

Review is required when a change touches shared builds, ABI, key or data formats, release, security, or device writes.
These changes can break other developers' builds or devices, so a reviewer other than the implementer checks the complete diff, provenance, tests, and claims.
A text-only or documentation-only change needs no independent review. Its author checks the links, commands, and contradictions.
Fix significant findings before integration and rerun the affected checks.
If the final revision changes, state which evidence remains applicable and rerun checks it invalidates.
CI must finish successfully for the proposed final head when CI is required.
A green earlier commit is not a green final commit.

Use a draft while required validation is missing.
A reviewed source foundation can be integrated with explicit limits if maintainers accept that scope.
It does not make a board “tested”. Update its DevBoards capability record only from corresponding evidence.
Keep hardware writes and restarts within the agreed device scope.

## 6. Record the resulting state

| State | Meaning |
| --- | --- |
| Prepared | A local patch and its evidence exist |
| Submitted | The accepting project has the actual PR or patch |
| Reviewed | Independent review findings are resolved for the proposed revision |
| Merged | The accepting branch contains the change |
| Released | An identified distributed build contains it |

Update the public overview and the owning component guide when behavior or support changes.
Record the integration SHA; retain the mapping if commits are squashed.
Report a merged patch as merged. Report release publication and physical-device acceptance only when their separate evidence exists.

## Development through agents

Use **EmberBSD Development** from [Ember-Agent-Skills](https://github.com/oxtech-ember/Ember-Agent-Skills).
The plugin supplies task instructions. It does not supply a device runtime or credentials.
Manual development does not require it; agent-assisted development should select its relevant skill.

Select the skill from the [skill table](https://github.com/oxtech-ember/Ember-Agent-Skills#ember-agent-skills).

Follow [plugin installation and update instructions](https://github.com/oxtech-ember/Ember-Agent-Skills#use-in-your-development-environment).
For Codex CLI with plugin support:

```sh
codex plugin marketplace add oxtech-ember/Ember-Agent-Skills --ref main
codex plugin list --marketplace ember-agent-skills --available --json
codex plugin add emberbsd-development@ember-agent-skills
```

Verify discovery in the client and record the plugin version with the change.
Reading a skill manually does not install it or prove agent behavior.
Start the task with the same problem, baseline, acceptance scenario, and deployment scope used above.
For example:

> Use emberbsd-repository-guide and emberbsd-add-board for the approved board-change request.
> Follow CONTRIBUTING.md. Record source/build/VM/hardware separately.
> Preserve parallel boot work. Prepare the patch and evidence for independent review.
> Perform board writes and restarts only within the agreed device scope.

The implementer's agent output is not an independent review.
When [review is required](#5-review-and-integrate), a separate reviewer inspects the patch and evidence.
An agent cannot accept its own hardware checks.

## Upstream NetBSD

Prepare upstream work separately against NetBSD's accepting revision and submission channel.
Use its [problem reports](https://www.netbsd.org/support/send-pr.html) or relevant technical mailing list.
Recheck [commit guidelines and AI policy](https://www.netbsd.org/developers/commit-guidelines.html) before submission.
NetBSD requires prior written core approval to commit LLM-generated code.
Disclose assistance; an EmberBSD review or merge does not supply that approval.
Submit a user's patch upstream only when the user authorizes that destination and submission.
