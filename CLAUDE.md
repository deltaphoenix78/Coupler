# CLAUDE.md

This repository's agent instructions live in [AGENTS.md](AGENTS.md). Read it first, then use the skills in `.claude/skills/`.

`.claude/skills/` is a generated copy of `.agents/skills/`, where the skills are written (other agents read them
there). To change a skill, edit it in `.agents/skills/`, then run `python3 tools/sync_skills.py`. Never edit
`.claude/skills/` directly: the change would be lost, and CI fails when the two differ.

@AGENTS.md
