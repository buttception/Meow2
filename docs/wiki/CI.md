# Continuous integration (GitHub Actions)

Every PR and every push to `main` builds and tests Meow2 automatically. The seven builds are split between the two ([below](#which-builds-run-when)):

| Job | Runs on | When |
|---|---|---|
| `Linux (Clang Debug)`, `Linux (Clang ASan+UBSan)`, `Linux (Clang TSan)` | GitHub-hosted Ubuntu 24.04 (free for public repos) | every PR (including forks), manual runs |
| `Linux (GCC Debug)` | GitHub-hosted Ubuntu 24.04 | push to `main`, manual runs |
| `Windows (MSVC debug)`, `Windows (MSVC relwithdebinfo)` | **your PC** (self-hosted runner, label `meow2`) | PRs from branches **in this repo**, manual runs. **Never for PRs from forks.** |
| `Windows (MSVC release)` | **your PC** | push to `main`, manual runs |
| `Build and test the zip (Windows)` (release.yml) | **your PC** | only when a `v*` tag is pushed to this repo (read-only token) |
| `Publish the GitHub Release` (release.yml) | GitHub-hosted Ubuntu | after the zip job; the only job with write access. See [Releases](Releases.md) |

Workflow: [`.github/workflows/ci.yml`](../../.github/workflows/ci.yml). Each job runs the same thing you run locally: `cmake --workflow --preset …`.

### Which builds run when

A merge to `main` mostly holds what its PR just tested, so running all seven builds on both would do most of the work twice (and the Windows ones run one after another, on your PC). A PR gets the builds that find the most: Clang, both sanitizers, and MSVC with asserts on, unoptimised and optimised. `main` gets the two that seldom find anything of their own: GCC's extra warnings, and Release.

- **So check `main`'s run after a merge**, and fix what it finds in the next PR. A release is tagged only once it's green; `release.yml` also builds and tests Release itself.
- **All seven on a branch:** for changes to the workflow, the compiler settings or anything meant for GCC or Release, start a manual run: Actions → *CI* → *Run workflow*, or

  ```
  gh workflow run ci.yml --ref <branch>
  ```

### Tests in parallel

ctest runs one test at a time by default. The Linux jobs set `CTEST_PARALLEL_LEVEL` to the machine's number of cores; on your PC it comes from the runner's `.env` ([below](#cpu-pinning)). So tests must not share files or ports: use a temporary folder named after the test.

---

## Why a self-hosted runner on a public repo needs care

A runner executes whatever the workflow file and the code being built tell it to. GitHub's own guidance is to *not* use self-hosted runners with public repos, because anyone can open a pull request from a fork, and that PR's code (or a modified workflow) would then run on your PC. Meow2 stays public by stacking several defences, so that no single mistake exposes the PC:

1. **The workflow never sends fork code to your PC.** The Windows job has
   `if: github.event_name != 'pull_request' || github.event.pull_request.head.repo.full_name == github.repository`.
   Only people with write access (you, and Claude through the GitHub App you installed) can push branches to this repo.
2. **Repo settings block untrusted workflow runs** (Step 2 below), as a second line of defence if the `if:` were ever removed.
3. **The runner is a non-admin Windows account** (Step 3). Even trusted-but-buggy code can't touch your files, install software or read your browser profile.
4. **No secrets and a read-only token.** Jobs get `contents: read` only, `persist-credentials: false` keeps the token out of `.git/config` on disk, and no repository secrets exist.
5. **Pinned actions.** `actions/checkout` is referenced by full commit SHA, so a hijacked tag can't swap in different code.
6. **`main` is protected** (Step 1): no direct pushes, no force-pushes, no deletion, merge only through a PR whose checks pass.

**What remains:** anyone with write access can still run code on your PC by pushing a branch. Keep write access to yourself (and the Claude GitHub App). Workflow changes always arrive as PRs you can read; check `.github/workflows/` changes in particular.

---

## Step 1 — Protect `main` (do this now)

GitHub → **Settings → Rules → Rulesets → New ruleset → New branch ruleset**:
- Name: `Protect main`, Enforcement: **Active**
- Target branches: **Add target → Include default branch**
- Tick:
  - ✅ **Restrict deletions**
  - ✅ **Block force pushes**
  - ✅ **Require a pull request before merging** → Required approvals: **0** (you can't approve your own PRs); *Allowed merge methods*: **Merge** only (keeps stacked PRs valid)
- Leave **Bypass list** empty
- **Create**

**After the CI PR is merged** (the checks only exist from then on), add required checks. Easiest: **Rulesets → ⋯ → Import a ruleset** with [`.github/rulesets/protect-main.json`](../../.github/rulesets/protect-main.json) (delete the old one first). Or edit the ruleset → ✅ **Require status checks to pass** → add `Linux (Clang Debug)`, `Linux (Clang ASan+UBSan)`, `Linux (Clang TSan)`, `Windows (MSVC debug)`, `Windows (MSVC relwithdebinfo)`. Never add `Linux (GCC Debug)` or `Windows (MSVC release)`: they don't run on PRs, so a PR would wait for them forever.
(Don't add required checks before that: open PRs without the workflow would be unmergeable. The same goes for every new job: add it to the required checks only after the PR that adds the job is merged.)

**Why only Debug on Linux:** the Linux jobs check *portability*: Clang (also the compiler for Android) and GCC (its own warnings, such as `-Wduplicated-cond` and `-Wlogical-op`, and a stricter front end) must both accept the code. Optimiser-dependent bugs are caught by the MSVC RelWithDebInfo and Release jobs, and later by the sanitizer jobs. Installing packages can be slow, so the downloaded `.deb` files are cached between runs (`actions/cache`).

If the ruleset was imported with older check names (e.g. `Linux (Clang Release)`), untick or re-import after this change, otherwise PRs wait forever for checks that no longer run.

The three Windows configs cover different things. **Debug** catches logic errors with asserts on. **RelWithDebInfo** is optimised but keeps asserts and debug info, so it catches bugs that only show up when the optimiser reorders or removes code (uninitialised reads, undefined behaviour, missing `volatile`/atomics). **Release** adds LTO and turns asserts off, which is what exported games ship.

## Step 2 — Lock down Actions settings

GitHub → **Settings → Actions → General**:
- **Actions permissions:** *Allow buttception, and select non-buttception, actions and reusable workflows* → ✅ *Allow actions created by GitHub* (nothing else). If shown, ✅ *Require actions to be pinned to a full-length commit SHA*.
  - **What this means for workflow changes:** only `actions/*` (GitHub's own: checkout, cache, upload-artifact, …) may appear in `uses:`. Install everything else with `run:` steps, as `ci.yml` does for Qt (aqtinstall) and the apt packages.
  - A third-party action makes GitHub refuse the **whole workflow**: the run ends as `startup_failure`, no job starts, and no failing check shows up on the PR. This happened between #59 and #64. Required status checks (Step 1) are what turn such a run into a blocked merge.
- **Fork pull request workflows from outside collaborators:** **Require approval for all external contributors**.
- **Workflow permissions:** **Read repository contents and packages permissions**; ❌ *Allow GitHub Actions to create and approve pull requests*.
- **Save** each section.

## Step 3 — Prepare a locked-down Windows account

In an **admin** PowerShell:
```powershell
# 1. A standard (non-admin) local user just for the runner
$pw = Read-Host -AsSecureString "Password for meow2-runner"
New-LocalUser -Name "meow2-runner" -Password $pw -PasswordNeverExpires -UserMayNotChangePassword -Description "GitHub Actions runner for Meow2"
# (do NOT add it to Administrators)

# 2. A folder for the runner, owned by you, writable by the runner account
New-Item -ItemType Directory -Path C:\actions-runner
icacls C:\actions-runner /grant "meow2-runner:(OI)(CI)M"
```

**Check your other drives.** Windows profiles (`C:\Users\<you>`) are private to you, but other drives such as `F:\` often grant *Authenticated Users* write access, which would include `meow2-runner`. Check with `icacls F:\`. If you see `Authenticated Users:(…M…)` or `Users:(…M…)`, deny the runner account on drives with personal data:
```powershell
icacls F:\ /deny "meow2-runner:(OI)(CI)(M)"
```
(The runner never needs `F:\Meow2`: it clones its own copy into `C:\actions-runner\_work`.)

## Step 4 — Install the build tools (system-wide)

- **Visual Studio 2022** (Community, or *Build Tools for Visual Studio 2022*) with the **Desktop development with C++** workload. It includes MSVC, *C++ CMake tools for Windows* (CMake + Ninja). Optional: *C++ Clang tools for Windows* (clang-format for `Format.Check`).
- **Git for Windows** (installed for all users, so `git` is on the system PATH). Without it, checkout can't fetch submodules.
- **Qt 6.12.0, MSVC 2022 64-bit kit**, in `C:\Qt\6.12.0\msvc2022_64` (the path `ci.yml` gives CMake; see [Building → Qt](Building.md#qt)).
  - The runner account only needs to *read* it. The default permissions of a folder in `C:\` already allow that; check with `icacls C:\Qt` (look for `Users:(…RX…)` or `Authenticated Users`).
  - Without it, the Windows jobs fail at configure with "Qt >= 6.8 (Widgets) not found".

## Step 5 — Register the runner

1. GitHub → **Settings → Actions → Runners → New self-hosted runner → Windows, x64**.
2. In an **admin** PowerShell, `cd C:\actions-runner`, then run GitHub's *Download* commands from that page.
3. Configure, using the token shown on that page (valid for 1 hour):
   ```powershell
   .\config.cmd --url https://github.com/buttception/Meow2 --token <TOKEN> `
       --name "$env:COMPUTERNAME-meow2" --labels meow2 --work _work `
       --runasservice --windowslogonaccount ".\meow2-runner" --windowslogonpassword "<password>"
   ```
   The labels `self-hosted, Windows, X64` are added automatically; `meow2` is what the workflow asks for.
4. The runner now shows as **Idle** under Settings → Actions → Runners.

## API docs on GitHub Pages

Workflow: [`.github/workflows/docs.yml`](../../.github/workflows/docs.yml). On every push to `main` (and on manual runs), it publishes the Doxygen reference to **https://buttception.github.io/Meow2/**.

1. **Build** (hosted Ubuntu, read-only token): check out **with submodules** (configuring needs the engine's libraries, e.g. spdlog, even with tests off), configure with `-DMEOW2_BUILD_TESTS=OFF`, build the `docs` target, and upload `docs/html` as a Pages artifact.
2. **Deploy** (hosted Ubuntu): `actions/deploy-pages` publishes the artifact. This is the only job with write permissions (`pages: write`, plus `id-token: write`, which proves to Pages that the upload came from this workflow). It runs no repository code.

**On pull requests, only the build runs** (check "Build API reference"), and the deploy job is skipped, so a PR can't publish anything. A change that breaks the docs build is caught on the PR, not after merging. (That's how #41 broke it: spdlog became required at configure time, and the docs workflow didn't check out submodules. Fixed in #43.)

**One-time setup (owner):** Settings → Pages → Build and deployment → Source: **GitHub Actions**. The first run after that creates the `github-pages` environment. Until it's set, the deploy job fails with `Failed to create deployment (status: 404) … Ensure GitHub Pages has been enabled`. Re-run it from the Actions tab after enabling.

## Download cache

Configure downloads DXC, the Agility SDK and FSR ([Building → Downloads](Building.md#downloads-at-configure-time)). On the self-hosted runner, the Windows jobs of `ci.yml` and `release.yml` set `MEOW2_DOWNLOAD_CACHE` to `${{ runner.tool_cache }}\meow2-downloads` (inside `C:\actions-runner\_work\_tool`). That folder survives between jobs, while the checkout is cleaned, so after the first job the files come from the PC and a server hiccup can't fail a build. Each cached file is checked against its pinned SHA-256 before use. Deleting the folder is always safe: the next job downloads again.

GitHub-hosted Linux jobs start from a fresh machine, so they rely on the retries alone.

## CPU pinning

The owner's PC has a Ryzen 9 9950X3D: two CCDs of 8 cores. CCD0 (logical processors 0–15) has the 96 MB V-Cache and is kept for the owner's own work; builds go to CCD1 (16–31). The Windows steps of `ci.yml` and `release.yml` read one optional variable:

| Variable | Example | Effect |
|---|---|---|
| `MEOW2_CPU_AFFINITY` | `FFFF0000` | The build and tests run through `start "" /b /wait /belownormal /affinity <mask>`: only on the processors the hex mask names, at below-normal priority. Every process the build starts (ninja, `cl.exe`, the linker, ctest, the tests) inherits both. Unset, the step runs as before |
| `CMAKE_BUILD_PARALLEL_LEVEL` | `16` | Ninja's job count; match it to the mask (16 logical processors) |
| `CTEST_PARALLEL_LEVEL` | `16` | How many tests ctest runs at once |

**Setting them (once, by the owner):** the runner reads a `.env` file in its own folder (`C:ctions-runner.env`) when it starts and gives every job those variables. One `NAME=value` per line, no quotes:

```
MEOW2_CPU_AFFINITY=FFFF0000
CMAKE_BUILD_PARALLEL_LEVEL=16
CTEST_PARALLEL_LEVEL=16
```

Then restart the service (`Restart-Service "actions.runner.*"`, as administrator). The values live only on the PC, never in the repository, so a fork or a GitHub-hosted runner can't set or see them, and changing the CPU means editing one file. The job log shows `Build pinned to CPU affinity mask FFFF0000` when it's on.

**Why in the step, not on the service:** Windows has no affinity setting for a service. A startup script could set it on the running `Runner.Listener`, but the runner restarts and updates itself, and the setting would quietly be lost. `start /affinity` in the step pins every build, every time, with Windows' own tool.

**Checking it:** while a job builds, `Get-Process cl | Select-Object Id, ProcessorAffinity` (as the runner's account or an administrator) shows `4294901760` (0xFFFF0000) for each compiler.

## How the Windows job finds Visual Studio

The step runs as a **batch (`cmd`) script**: `vswhere.exe` (always installed with Visual Studio) finds the newest VS 2022 with the x64 C++ tools, and `vcvars64.bat` loads its developer environment (`cl`, `cmake`, `ninja` on PATH), exactly like a *Developer Command Prompt for VS 2022*. Then it runs `cmake --workflow --preset windows-msvc-<config>`.

Why not PowerShell: Actions writes every step to an unsigned temporary `.ps1`. If the PC's execution policy is `AllSigned` (or set by Group Policy), PowerShell refuses to run it (`… is not digitally signed`). Batch files aren't covered by the execution policy, so the job works without loosening that setting.

## Day-to-day

- **Turn it off when you don't want builds:** `Stop-Service "actions.runner.*"` (or Services → *GitHub Actions Runner* → Stop / Startup type *Manual*). Windows jobs then wait in the queue (up to 24 h) until you start it again.
- **Re-run a job:** PR → *Checks* → *Re-run jobs*. **Run on any branch manually:** *Actions → CI → Run workflow*.
- **Updates:** the runner updates itself; keep Visual Studio updated.
- **Remove the runner:** `.\config.cmd remove --token <removal token from the Runners page>`.

## Even safer (optional)

- Run the runner inside a **Hyper-V VM** (or a separate PC) instead of on your main Windows install. That's full isolation, but GPU tests (later milestones) then need GPU passthrough.
- Make the repo **private** while it's early: then fork PRs can't exist at all. (Private repos have limited free hosted-runner minutes; the self-hosted runner is unaffected.)
