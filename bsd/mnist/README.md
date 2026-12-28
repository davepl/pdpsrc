# MNIST on a PDP-11

One ANSI C89 source file trains and runs a handwritten digit classifier.
The included 5,124-byte model scores **9,855/10,000 (98.55%)** on the
standard MNIST test set. It was trained on the 60,000 training images
in file order for ten passes. The classifier uses integer arithmetic,
standard C library calls and one image buffer. It needs no overlays,
floating-point hardware, math library or external ML software.

## Try it

Run these commands in this directory on Linux, macOS or 2.11BSD with an ANSI compiler.
The Makefile selects separate instruction and data spaces (`-i`) on the PDP-11.

```sh
make
make check
./mnist show digits.idx
```

For a strict C89 build with GCC or Clang, use
`cc -std=c89 -pedantic -O2 -o mnist mnist.c`.

From the PDPSRC repository root, `make` builds the classifier along with
the other BSD programs. To build and check just the classifier, run these
commands from the repository root.

```sh
cd bsd
make SUBDIRS=mnist
cd mnist
make check
```

`make install` in this directory copies the built executable to `/usr/bin`
by default. The model stays in the source directory. When running the
installed command from elsewhere, pass the model path explicitly. This
example runs from the repository root.

```sh
mnist test bsd/mnist/digits.idx bsd/mnist/labels.idx bsd/mnist/mnist.dat
```

The native SIMH PDP-11/83 build on Minerva measured 10,112 bytes of text,
1,070 bytes of initialized data and 22,374 bytes of BSS. This includes
the trainer. The static data total excludes the stack and stdio buffers.
All 10,000 predictions matched the Linux and macOS builds. One complete
60,000-image training pass on the PDP-11 produced the same model bytes
as one pass on macOS. GCC on Linux and Clang on macOS each reproduced
the included ten-pass model.

## Commands

```text
mnist show    images [model]
mnist predict images [model]
mnist test    images labels [model]
mnist train   images labels output [epochs]
```

* `show` prints each image as ASCII art with the predicted digit.
* `predict` prints one digit per line, in input order.
* `test` reports the number correct and accuracy.
* `train` starts with zero weights, reads the files once per epoch and
  writes a new model to `output`, replacing any existing file there.
  Choose 1 to 10 epochs. The default is 10. The training log counts
  predictions made before each update. Use `test` with the saved model
  to measure held-out accuracy.

The default model is `mnist.dat` in the working directory. The program
expects uncompressed MNIST IDX files. Image files have four big-endian
32-bit fields (2051, count, 28, 28), then 784 bytes per image in row
order. Use bright strokes on a black background, centered like MNIST.
Label files have two fields (2049, count), then one byte per digit.

## Reproduce the full run

If the four uncompressed files are already in `data/`, skip the download.
Otherwise, fetch MNIST from the Google-hosted mirror on a modern host
with `curl` and `gzip`. The short local names also work on the PDP-11.

```sh
mkdir -p data
base=https://storage.googleapis.com/cvdf-datasets/mnist
for set in train t10k
do
    curl -fL "$base/$set-images-idx3-ubyte.gz" -o "data/$set.im.gz" || exit 1
    curl -fL "$base/$set-labels-idx1-ubyte.gz" -o "data/$set.lb.gz" || exit 1
    gzip -dc "data/$set.im.gz" > "data/$set.im" || exit 1
    gzip -dc "data/$set.lb.gz" > "data/$set.lb" || exit 1
done
```

```sh
./mnist test data/t10k.im data/t10k.lb
./mnist train data/train.im data/train.lb data/new.dat
cmp mnist.dat data/new.dat
./mnist test data/t10k.im data/t10k.lb data/new.dat
```

Only the test images and labels (about 7.5 MiB) are needed for the
first command. The bundled `digits.idx` and `labels.idx` contain the
first test example of each digit, sorted from 0 to 9. Their zero-based
source indices are 3, 2, 1, 18, 4, 8, 11, 0, 61 and 7. The small set
is a smoke test. MNIST was assembled by Yann LeCun, Corinna Cortes and
Christopher J. C. Burges.

## How it fits

1. Estimate horizontal and vertical gradients with pixel differences.
   Each gradient votes for axis and diagonal directions in the four
   nearest cells of an 8 by 8 grid. Compress each of the 512 histogram
   bins to 0 through 15. Blank regions then cost no multiplies.
2. Take ten dot products and choose the largest score. Training uses a
   multiclass margin perceptron. If the correct digit leads its strongest
   rival by less than 20,000, add the features to the correct weights
   and subtract them from the rival's weights.
3. Limit weights to magnitude 2,046. The largest possible product is
   30,690, which fits in a signed 16-bit integer. Scores use `long`.
   Two 512 by 10 arrays of 16-bit weights use 20,480 bytes together.
   The second holds a running sum of up to six snapshots per pass,
   each divided by four to keep the sum in range.
4. Average and quantize the snapshots for inference. The model contains
   the four ASCII bytes `HOG1`, then one byte per weight in feature order,
   digits 0 through 9 within each feature. Subtract 128 to decode a byte.
   No native integers or structs are written to disk.
