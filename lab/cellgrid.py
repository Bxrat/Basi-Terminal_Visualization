# Art mode geometry. Every terminal cell is analysed as a CELL_W x CELL_H block
# of pixels (8x16 = the Linux console font). Anything that depends on the cell
# size reads it from CellGeometry, so the analysis resolution changes here only.
CELL_W = 8
CELL_H = 16


class CellGeometry:
    def __init__(self, cols, rows, cell_aspect, cell_w=CELL_W, cell_h=CELL_H):
        self.cols = cols
        self.rows = rows
        self.cell_w = cell_w
        self.cell_h = cell_h
        # analysis canvas: one block of cell_w x cell_h pixels per cell
        self.width = cols * cell_w
        self.height = rows * cell_h
        # on-screen height / width of one canvas pixel; cell_aspect is the
        # terminal cell's (about 2.0), so 8x16 blocks give square pixels
        self.pixel_aspect = cell_aspect * cell_w / cell_h


def blocks(canvas, geometry):
    # (height, width, ...) canvas -> (rows, cols, cell_h, cell_w, ...) view, no copy:
    # blocks(canvas, g)[y, x] is the pixel block behind cell (y, x).
    tail = canvas.shape[2:]
    shaped = canvas.reshape((geometry.rows, geometry.cell_h, geometry.cols, geometry.cell_w) + tail)
    return shaped.swapaxes(1, 2)
