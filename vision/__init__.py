# vision: basi's worker (sources, fitting, the art engine with its C kernels).
#
# Library threads (decision 2026-12-07, docs/actions_taken.txt #036, #037):
# NumPy's OpenBLAS and OpenCV keep their idle threads spinning; the worker
# burnt ~10x the CPU it needed, taking cores from the terminal that draws the
# frames. Set before NumPy / OpenCV load (a value already in the environment
# wins): OpenBLAS one thread (its only use, the glyph matrix product, is
# tiny), OpenCV up to 4 threads that sleep instead of spinning. The engine's
# heavy loops run in vision/native with their own sleeping threads.
import os

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")
os.environ.setdefault("OMP_NUM_THREADS", "1")
os.environ.setdefault("OPENCV_THREAD_POOL_ACTIVE_WAIT_THRESHOLD", "0")

import cv2  # noqa: E402

cv2.setNumThreads(min(4, os.cpu_count() or 1))
