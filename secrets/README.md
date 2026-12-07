# Secrets (not committed)

This folder is for local credentials only. `.gitignore` excludes everything here except this
README, so nothing in `secrets/` can be committed by accident.

## GitHub token for `tools/github_upload.ps1`

1. Open https://github.com/settings/tokens and create a **fine-grained personal access token**.
2. Repository access: your account (so it can create the repository), or the existing repository.
3. Permissions: **Contents: Read and write**, and **Administration: Read and write** if the
   script should create the repository for you.
4. Copy the token into `secrets/github-token.txt` (one line, no quotes).
5. Run `.\tools\github_upload.ps1 -Repo StickTime-CYD` (add `-Private` if you want a private repo).

Revoke the token when you are done with the upload. Never paste it into a chat, an issue or a
commit - GitHub also rejects pushes that contain one.

## Safer alternatives

- `gh auth login` (GitHub CLI) keeps the token in the OS credential store; the same upload can be
  done with `gh repo create` and `git push`.
- An SSH key (`ssh-keygen`, add the public key to GitHub) avoids tokens entirely; the upload
  script can be changed to use the SSH remote.
