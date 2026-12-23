CC := ${HOST_CC}
CXX := ${HOST_CXX}

.PATH: ${ROOT_SOURCE_DIR}/Kernel/IOKitUser
SRCS =	plktool.c \
	macho.c \
	kext.c \
	IOCFSerialize.c
OBJS = ${SRCS:%.c=%.o}

CFLAGS = -I${ROOT_SOURCE_DIR}/Kernel/kext_tools/FILES/3rd \
	-I${ROOT_SOURCE_DIR}/Developer/Default.xctoolchain/include \
	-I${ROOT_SOURCE_DIR}/Kernel/xnu/libkern \
	-I${ROOT_SOURCE_DIR}/Kernel/IOKitUser/kext.subproj \
	-I${ROOT_SOURCE_DIR}/Kernel/IOKitUser \
	-include${.CURDIR}/../include/Availability.h \
	-include${.CURDIR}/../include/AvailabilityInternal.h \
	-include${.CURDIR}/../include/AvailabilityMacros.h \
	-include${.CURDIR}/../include/AvailabilityVersions.h \
	-D__APPLE_CPP__ -D__LITTLE_ENDIAN__ -w -g -O0

# This uses Open CF-Lite, not our CoreFoundation. Make sure you have
# it installed! (opencflite in AUR)
LDFLAGS = -L${TOOLCHAIN}/usr/lib \
	  -lkxld -lmacho -lstuff -lCoreFoundation -luuid -lssl -lcrypto \
	  -lz -lbsd -lc++

.if "${.MAKE.OS}" == "Linux"
# plktool links against CoreFoundation; the in-tree CF is Mach-O and the
# full CF+dispatch host build is not available on Linux.  Building the rest
# of the world is still useful, so skip plktool here and let kernelcache
# generation be handled separately.
all: .PHONY
	@echo "Skipping plktool on Linux host (requires host CoreFoundation)"

${TOOLS}/plktool: .PHONY
	@echo "Skipping plktool on Linux host (requires host CoreFoundation)"
.else
all: .PHONY
${TOOLS}/plktool: .PHONY
.endif
