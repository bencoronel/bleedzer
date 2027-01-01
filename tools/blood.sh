# source this from the root, with Blood on the PATH: $blood is the folder of the one that builds, with its licenses.
# The one on the PATH may only start the version that workspace.blood names.
blood=$HOME/.blood/toolchains/v$(blood --version | cut -d' ' -f2)
[ -d "$blood" ] || blood=$(dirname "$(readlink -f "$(command -v blood)")")
