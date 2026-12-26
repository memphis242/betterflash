#!/usr/bin/env bash
#
# Mark a commit for deployment, ON THE WORKSTATION: make a signed tag named
# deploy-<UTC time> and push it. The box looks for a new one every day
# (bfs-deploy), and deploys it if the signature is yours and its CI passed.
#
#   server/deploy/vultr/scripts/deploy-tag.sh [COMMIT]   (default: origin/main)
#   server/deploy/vultr/scripts/deploy-tag.sh signer     print the line for the
#                                                        box's /etc/bfs/deploy-signers
#
# Signs with the SSH key whose public half is $BFS_DEPLOY_KEY (default
# ~/.ssh/id_ed25519.pub). git's own configuration is neither needed nor changed.
set -Eeuo pipefail
die() { printf 'deploy-tag: %s\n' "$*" >&2; exit 1; }

key=${BFS_DEPLOY_KEY:-$HOME/.ssh/id_ed25519.pub}
[[ -f $key ]] || die "no public key at $key; set BFS_DEPLOY_KEY to the .pub file of the key that signs deployments"
(( $# <= 1 )) || die "usage: deploy-tag.sh [COMMIT] | signer"
public=$(awk 'NR == 1 && NF >= 2 { print $1, $2 }' "$key")
[[ $public == ssh-* || $public == sk-ssh-* || $public == ecdsa-* ]] || die "$key does not hold an SSH public key"
if [[ ${1:-} == signer ]]; then
  # Without the key's comment, which often names a person and a machine.
  printf 'deploy namespaces="git" %s\n' "$public"
  exit 0
fi

cd "$(dirname "${BASH_SOURCE[0]}")"
git fetch --quiet origin main || die "could not fetch origin/main (git's message is above)"
commit=$(git rev-parse --verify --quiet "${1:-FETCH_HEAD}^{commit}") || die "'${1:-}' is not a commit here"
git merge-base --is-ancestor "$commit" FETCH_HEAD \
  || die "$commit is not on origin/main; push it there first, so that what is deployed is what main records"
tag="deploy-$(date -u +%Y%m%dT%H%M%SZ)"
git log -1 --format='deploy-tag: %h  %cs  %s' "$commit"
git -c gpg.format=ssh -c user.signingkey="$key" tag --sign --message "Deploy ${commit:0:10}" "$tag" "$commit" \
  || die "git could not sign the tag (its message is above). ssh-add the key if it has a passphrase."
if ! git push --quiet origin "refs/tags/$tag"; then
  git tag --delete "$tag" >/dev/null
  die "could not push $tag (git's message is above), so it was deleted again"
fi
printf 'deploy-tag: pushed %s. The box deploys it at its next daily check (10:30 UTC) once CI has passed; to do it now, on the box: bfs-deploy\n' "$tag"
printf 'deploy-tag: to withdraw it before that: git push origin :refs/tags/%s && git tag -d %s\n' "$tag" "$tag"
