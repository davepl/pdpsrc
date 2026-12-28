#!/bin/sh
# Run from the directory containing the classifier and its sample files.
work=check.$$
mkdir "$work" || exit 1
trap 'status=$?; rm -f "$work"/out "$work"/model "$work"/bad; rmdir "$work"; exit $status' 0
trap 'exit 1' 1 2 15

./mnist test digits.idx labels.idx > "$work/out" || exit 1
grep '^10/10 correct (100.00%)$' "$work/out" || exit 1
./mnist predict digits.idx > "$work/out" || exit 1
cmp - "$work/out" <<'DIGITS' || exit 1
0
1
2
3
4
5
6
7
8
9
DIGITS

# A deliberately tiny training set tests writing and reloading weights.
./mnist train digits.idx labels.idx "$work/model" > "$work/out" || exit 1
./mnist test digits.idx labels.idx "$work/model" > "$work/out" || exit 1
grep '^10/10 correct' "$work/out" || exit 1

dd if=digits.idx of="$work/bad" bs=32 count=1 2>/dev/null || exit 1
# The original Bourne shell on 2.11BSD has no shell functions.
for args in "predict $work/bad" "test digits.idx digits.idx" \
    "predict digits.idx labels.idx" "train digits.idx labels.idx $work/model 11"
do
    if ./mnist $args > "$work/out" 2>&1; then
        echo "Unexpected success for $args"
        exit 1
    fi
done
echo "All checks passed."
