# bench/cppcon2024's image (GCC 16.2 and the Debian packages of the other libraries) plus valgrind,
# python3 and lz4. run_x86.sh builds the base image first.
FROM xo-cppcon24
RUN apt-get update -qq && apt-get install -y -qq --no-install-recommends valgrind python3 liblz4-dev \
    && rm -rf /var/lib/apt/lists/*
