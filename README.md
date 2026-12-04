This project is a simple test of Daisy Seed 3 bring-up, and in particular linking libDaisy for peripheral configuration.

The arm-gcc toolchain is provided via Docker image ds3-arm defined at tools/docker/Dockerfile

git submodule add https://github.com/daisyaudio/libDaisy.git libs/libDaisy

docker build -t ds3-arm tools/docker

