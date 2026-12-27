import os

Import("env")

path = os.path.join(env.subst("$PROJECT_PACKAGES_DIR"), "toolchain-riscv32-esp", "bin")
if os.path.isdir(path):
    env.PrependENVPath("PATH", path)
