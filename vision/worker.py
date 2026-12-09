# Entry point started by the core: python -m vision.worker <source>
# Serves frame requests over the bridge until the core closes it.
#   photo mode: fit the source into the pixel matrix the core encodes
#   art mode  : fit the source into the analysis canvas, the engine fills cells
#               (vision/art.py; raw flag: vision/baseline.py for comparison;
#               classes flag: vision/classify.py debug view); video colours
#               are stabilised between frames (art.stabilise)
import sys
import time
import traceback

import vision.art as art
import vision.baseline as baseline
import vision.bridge as br
import vision.cellgrid as cg
import vision.classify as cl
import vision.light as light
import vision.scale as sc
import vision.sources as src


class ArtStage:
    # Runs the engine only when its input changed (new frame, size or flags);
    # otherwise copies the previous cells (static images, repeated video frames).
    # Between two frames of the same size and options the colours are
    # stabilised (art.stabilise): video noise does not repaint the screen.
    def __init__(self):
        self.canvas_cache = sc.FitCache()
        self.light = light.Light()
        self.key = None
        self.cells = None

    def fill(self, image, image_version, request, frame):
        key = (image_version, request.width, request.height, request.aspect, request.flags)
        if key != self.key:
            geometry = cg.CellGeometry(request.width, request.height, request.aspect)
            canvas = self.canvas_cache.get(image, image_version, geometry.height, geometry.width,
                                           geometry.pixel_aspect)
            region = self.canvas_cache.region
            if request.light:           # dark / flat scenes (#043); the cache keeps the original
                canvas = canvas.copy()
                self.light.apply(canvas, region, key=key[1:4])
            if request.classes:
                cl.process(canvas, geometry, frame, region=region)
            elif request.raw:
                baseline.process(canvas, geometry, frame, fill=request.fill)
            else:
                art.process(canvas, geometry, frame, fill=request.fill, region=region)
            if (not request.classes and self.key is not None and key[1:] == self.key[1:]
                    and self.cells.shape == frame.shape):
                art.stabilise(frame, self.cells)
            self.cells = frame.copy()
            self.key = key
        else:
            frame[:] = self.cells


def serve(link, spec):
    source = src.open_source(spec)
    link.hello(source.label, br.HELLO_MEDIA_FILE if source.media_file else 0)
    photo = sc.FitCache()
    photo_light = light.Light()
    art_stage = ArtStage()
    while True:
        request = link.wait_request()
        if request is None:
            return
        began = time.perf_counter_ns()
        frame = link.frame_view(request)
        image = source.read(request.clock)
        if request.is_art:
            art_stage.fill(image, source.version, request, frame)
        else:
            photo.fill(image, source.version, frame, request.aspect)
            if request.light:
                photo_light.apply(frame, photo.region, key=(request.width, request.height))
        del frame
        media = source.media_time(request.clock) if source.media_file else 0.0
        link.submit(request, time.perf_counter_ns() - began, media)


def main(argv):
    link = br.Bridge.from_env()
    spec = argv[1] if len(argv) > 1 else "test"
    try:
        serve(link, spec)
    except Exception as error:
        traceback.print_exc()           # stderr is the worker log
        try:
            link.error(f"{type(error).__name__}: {error}")
        except OSError:
            pass
        return 1
    finally:
        link.close()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
