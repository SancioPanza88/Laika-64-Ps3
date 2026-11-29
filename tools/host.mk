# Build di prova su PC Linux: stesso core e stessa interfaccia del PS3, senza PSL1GHT
# (nessuna finestra: fotogrammi salvati come PPM, tasti da script; vedi platform_host.c).
# Uso: make -f tools/host.mk -j8 && LAIKA_ROM=gioco.z64 ./host/laika-host
CC       ?= gcc
CXX      ?= g++
SAN      ?= -fsanitize=address,undefined
COMMON   := -O2 -g -MMD -MP -fno-strict-aliasing -frounding-math -fwrapv -ffp-contract=off -DZ_SOLO \
            -DH64_VERSION=$(shell cat VERSION) -DLAIKA_PS3_VERSION=\"$(shell cat PORT_VERSION)\" -DLAIKA_BUILD=\"host\" \
            -Icore -Irender -Iplatform/ps3 -Iplatform/ps3/compat -Ithird_party/zlib -DH64_D3D_COMPAT
CFLAGS   := $(COMMON) -std=gnu99 -Wall -Wno-unused-function
CXXFLAGS := $(COMMON) -std=gnu++11 -Wall -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare
CORE_SRC := $(wildcard core/*/*.cpp)
ZLIB_SRC := $(wildcard third_party/zlib/*.c)
FE_C     := $(filter-out platform/ps3/platform_ps3.c,$(wildcard platform/ps3/*.c))
FE_CPP   := $(wildcard platform/ps3/*.cpp) $(filter-out platform/ps3/compat/d3d9rsx.cpp,$(wildcard platform/ps3/compat/*.cpp)) $(wildcard render/xenos/*.cpp)
OBJ      := $(patsubst %.cpp,host/obj/%.o,$(CORE_SRC) $(FE_CPP)) $(patsubst %.c,host/obj/%.o,$(ZLIB_SRC) $(FE_C))

host/laika-host: $(OBJ)
	$(CXX) $(SAN) -o $@ $^ -lpthread -lm

host/obj/render/%.o: render/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(SAN) -c $< -o $@

host/obj/platform/%.o: platform/%.cpp platform/ps3/*.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(SAN) -c $< -o $@

host/obj/platform/%.o: platform/%.c platform/ps3/*.h
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SAN) -c $< -o $@

host/obj/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

host/obj/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -w -c $< -o $@

clean:
	rm -rf host

-include $(OBJ:.o=.d)
