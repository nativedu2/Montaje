"""Command line used by Montaje C++: python -m montaje.ai.cli COMMAND JOB.json

Commands:
  shots  - turns photos (and/or text) into video shots with the same pipeline as the AI studio.
           job: {"project_id", "profile", "aspect", "style", "negative",
                 "shots": [{"id", "prompt", "photo", "seconds", "seed"}]}
           result: {"items": [{"id", "path"}]} in the same order as the shots.
Progress goes to stdout as one JSON object per line, like the worker.
"""
from __future__ import annotations

import json
import sys
import traceback


def emit(kind, **fields):
    print(json.dumps({"type": kind, **fields}, ensure_ascii=False), flush=True)


def _shots(job):
    from .pipeline import FilmJob, Runner, new_script, new_shot
    script = new_script()
    for key in ("profile", "aspect", "style", "characters", "negative"):
        if job.get(key):
            script[key] = job[key]
    ids = []
    for s in job["shots"]:
        shot = new_shot()
        shot.update({"id": s["id"], "prompt": s.get("prompt", ""), "photo": s.get("photo", ""), "dialogue": "",
                     "lipsync": False, "seconds": float(s.get("seconds", 5)), "photo_motion": "ai"})
        if s.get("seed"):
            shot["seed"] = int(s["seed"])
        script["shots"].append(shot)
        ids.append(s["id"])
    runner = Runner(lambda v, m: emit("progress", value=round(float(v), 4), message=m))
    results = FilmJob(script, job.get("project_id", "montaje"), runner).run()
    return {"items": [{"id": i, "path": r["path"]} for i, r in zip(ids, results)]}


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    from .models import prepare_environment
    prepare_environment()
    command, path = argv[0], argv[1]
    try:
        with open(path, encoding="utf-8") as f:
            job = json.load(f)
        if command == "shots":
            result = _shots(job)
        else:
            raise RuntimeError(f"Orden desconocida: {command}")
        emit("done", result=result)
        return 0
    except BaseException as e:  # noqa: BLE001
        traceback.print_exc()
        emit("error", message=str(e) or e.__class__.__name__)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
