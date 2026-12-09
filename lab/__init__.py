# lab: the art engine's Python laboratory (decision 2026-12-07, PROJE_REHBERI 3.6).
# Self-contained: imports nothing from vision/, basi never runs it.
#   - engine behaviour is decided here first (the reference / specification)
#   - the running worker (vision/ + its C kernels in vision/native/) follows it;
#     testbench/equivalence.py proves both give the same cells
#   - flow is one way: lab -> C, never a behaviour change made in C first
# Try an idea: .venv/bin/python -m lab.run IMAGE_OR_VIDEO [options]  (see lab/run.py)
