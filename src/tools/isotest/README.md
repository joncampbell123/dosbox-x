# Files beyond 4 GB on DVD images

    isobig.py [--dosbox PATH] [--keep]

Makes a DVD image (ISO 9660 and UDF on one disc) with files before, across and beyond the first 4 GB, one of them with the
largest size that DOS has, 4 GB - 1. `isobig.c` reads them in DOSBox-X's own DOS from the image mounted with IMGMOUNT, once with
each file system: whole, in pieces, after seeks from the start, the position and the end. The data and the positions have to be
those that `isobig.py` calculates.

The image has holes and needs only a few MB on the disk. Needs Open Watcom and genisoimage, takes a few seconds.
