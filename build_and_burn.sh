#!/bin/bash

# Build (via Docker) + ISP burn of bootloader + main app (see burn.sh).
# The Docker image is built from tools/docker/avr-latest when missing.

# Default configurations
IMAGE="avr-last"
DOCKERFILE_DIR="tools/docker/avr-latest"
FORCE_BUILD=0
KEEP_EEPROM=""
VARIANT="${VARIANT:-sht}"   # sht | ds | co2 | shtds | co2ds (see make.sh)

# Display usage if requested
if [ "$1" == "-h" ] || [ "$1" == "--help" ]; then
    echo "Usage: [ISP_PORT=/dev/ttyACM0] ./build_and_burn.sh [sht|ds|co2|shtds|co2ds] [--keep-eeprom] [--force]"
    echo "Example: ISP_PORT=/dev/ttyACM1 ./build_and_burn.sh co2 --keep-eeprom"
    echo "  --keep-eeprom  Keep address, offsets and OSCCAL of an already deployed satellite"
    echo "  --force        Force rebuild even if sources unchanged"
    exit 0
fi

for arg in "$@"; do
    case "$arg" in
        sht|ds|co2|shtds|co2ds) VARIANT=$arg ;;
        --keep-eeprom)          KEEP_EEPROM="--keep-eeprom" ;;
        --force)                FORCE_BUILD=1 ;;
        *) echo "Unknown argument: $arg (see --help)"; exit 1 ;;
    esac
done

# --- Make sure the Docker image exists ---
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    echo "======================================"
    echo " Docker image '$IMAGE' missing — building"
    echo "======================================"
    docker build -t "$IMAGE" "$DOCKERFILE_DIR"
    if [ $? -ne 0 ]; then
        echo "Docker image build failed! Aborting."
        exit 1
    fi
fi

# --- Check if sources changed since last build ---
HASH_FILE="build/.srchash"
src_hash() {
    find main.c boot.c crt1.S make.sh libs/ devs/ \( -name '*.c' -o -name '*.h' -o -name '*.S' -o -name 'make.sh' \) 2>/dev/null | sort | xargs cat 2>/dev/null | grep -v 'SWVers' | { cat; echo "$VARIANT"; } | shasum -a 256 | awk '{print $1}'
}
CURRENT_HASH=$(src_hash)

NEED_BUILD=1
if [ "$FORCE_BUILD" -eq 0 ] && [ -f boot.hex ] && [ -f boot.eep ] && [ -f "main_$VARIANT.hex" ] && [ -f "$HASH_FILE" ]; then
    SAVED_HASH=$(cat "$HASH_FILE")
    if [ "$CURRENT_HASH" == "$SAVED_HASH" ]; then
        NEED_BUILD=0
        echo "======================================"
        echo " Sources unchanged — skipping build    "
        echo "======================================"
    fi
fi

if [ "$NEED_BUILD" -eq 1 ]; then
    echo "======================================"
    echo " Building AVR firmware '$VARIANT' (via Docker)"
    echo "======================================"
    TTY_FLAGS=""
    [ -t 0 ] && TTY_FLAGS="-it"
    docker run $TTY_FLAGS --rm -v "$PWD":/opt/src "$IMAGE" /bin/bash -c "cd /opt/src && ./make.sh $VARIANT"
    BUILD_STATUS=$?

    if [ $BUILD_STATUS -ne 0 ]; then
        echo "Build failed! Aborting."
        exit 1
    fi

    # save hash AFTER build (make.sh increments version in main.c)
    mkdir -p build
    echo "$CURRENT_HASH" > "$HASH_FILE"
fi

echo ""
echo "======================================"
echo " Burning bootloader + main_$VARIANT.hex (ISP ${ISP_PORT:-/dev/ttyACM0})"
echo "======================================"
./burn.sh "$VARIANT" $KEEP_EEPROM || { echo "Burn failed!"; exit 1; }

echo "Done!"
