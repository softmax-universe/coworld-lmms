"""Disposable cogent workspaces for the session scripts here: each is a run of test-workspace.py.

`start(log)` gives the process and what a copy of LMMS needs in its environment to connect to that
cogent; `stop(processes)` ends them, and each then removes its container, volume and cache. It needs a
metta checkout with its Python set up (METTA, or `metta` beside this repository), Docker, the workspace
image (TEST_WORKSPACE_IMAGE, or aide-harness-v4:canary-local) and the token broker's `user/ide-testing`.
"""
import json
import os
import signal
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
METTA = os.environ.get("METTA") or os.path.normpath(os.path.join(HERE, "..", "..", "..", "metta"))


def start(log):
    """Starts a workspace and waits for its cogent. `log` is a path for what it says meanwhile."""
    python = os.path.join(METTA, ".venv", "bin", "python")
    if not os.path.exists(python):
        raise SystemExit(f"No metta checkout with a .venv at {METTA}: set METTA.")
    command = [python, "scripts/token_broker_client.py", "exec", "--scope", "user/ide-testing",
               "--reason", "Try LMMS sessions with a disposable test cogent workspace", "--",
               python, os.path.join(HERE, "test-workspace.py")]
    if os.environ.get("TEST_WORKSPACE_IMAGE"):
        command.append(os.environ["TEST_WORKSPACE_IMAGE"])
    # A group of its own, so that a Ctrl-C at the terminal reaches it only through stop().
    process = subprocess.Popen(command, cwd=METTA, stdout=subprocess.PIPE, stderr=open(log, "w"), text=True,
                               start_new_session=True, env=dict(os.environ, TEST_WORKSPACE_LOG=log + ".container"))
    line = process.stdout.readline()
    if not line:
        raise SystemExit(f"The test workspace did not start: see {log}")
    workspace = json.loads(line)["workspace"]
    return process, {"AIDE_RELAY_URL": workspace["relay"], "AIDE_WORKSPACE_ID": workspace["id"],
                     "SOFTMAX_TOKEN": workspace["token"]}


def stop(processes):
    """Ends the workspaces and waits until each has removed what it made."""
    for process in processes:
        if process.poll() is None:
            process.send_signal(signal.SIGTERM)
    for process in processes:
        try:
            process.wait(90)
        except subprocess.TimeoutExpired:
            process.kill()
            # What a killed one left: everything with the label.
            subprocess.run(["python3", os.path.join(HERE, "test-workspace.py"), "--sweep"], check=False)
