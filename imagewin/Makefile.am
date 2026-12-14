# Modified 2026 for the Britannia Relit fork (HD lighting, smooth walking).
AM_CPPFLAGS = -I$(top_srcdir)/headers -I$(top_srcdir) -I$(top_srcdir)/files \
		-I$(top_srcdir)/shapes -I$(top_srcdir)/objs -I$(top_srcdir)/conf \
		$(SDL_CFLAGS) $(PNG_CFLAGS) $(INCDIRS) $(WINDOWING_SYSTEM) \
		$(DEBUG_LEVEL) $(OPT_LEVEL) $(WARNINGS) $(CPPFLAGS)

if HAVE_SDL
noinst_LTLIBRARIES = libimagewin.la

libimagewin_la_SOURCES = \
	gbuffer.h \
	ibuf8.cc \
	ibuf8.h \
	imagebuf.cc \
	imagebuf.h \
	iwin8.cc \
	iwin8.h

if BUILD_EXULT
libimagewin_la_SOURCES += \
	imagewin.cc \
	imagewin.h \
	colorlut.cc \
	colorlut.h \
	lightrender.cc \
	lightrender.h \
	screenframe.cc \
	screenframe.h \
	shaders/air.frag.spv.h \
	shaders/ao.frag.spv.h \
	shaders/bloom.frag.spv.h \
	shaders/blur.frag.spv.h \
	shaders/crt.frag.spv.h \
	shaders/depth.frag.spv.h \
	shaders/glow.frag.spv.h \
	shaders/lighting.frag.spv.h \
	shaders/mask.frag.spv.h \
	shaders/tree.frag.spv.h \
	shaders/ocean.frag.spv.h \
	shaders/occlusion.frag.spv.h \
	shaders/post.frag.spv.h \
	shaders/sea_flow.frag.spv.h \
	shaders/sea_foam.frag.spv.h \
	shaders/sea_level.frag.spv.h \
	shaders/shore.frag.spv.h \
	shaders/wake.frag.spv.h \
	shaders/water.frag.spv.h \
	save_screenshot.cc \
	manip.h \
	scale_2x.cc \
	scale_2x.h \
	scale_bilinear.cc \
	scale_bilinear.h \
	scale_hq2x.cc \
	scale_hq2x.h \
	scale_hq3x.cc \
	scale_hq3x.h \
	scale_hq4x.cc \
	scale_hq4x.h \
	scale_hqnx.h \
	scale_interlace.cc \
	scale_interlace.h \
	scale_point.cc \
	scale_point.h \
	scale_2xSaI.cc \
	scale_2xSaI.h \
	ArbScaler.h \
	BilinearScaler.cpp \
	BilinearScaler.h \
	BilinearScalerInternal.h \
	BilinearScalerInternal_2x.cpp \
	BilinearScalerInternal_Arb.cpp \
	BilinearScalerInternal_X1Y12.cpp \
	BilinearScalerInternal_X2Y24.cpp \
	PointScaler.cpp \
	PointScaler.h \
	scale_xbr.cc \
	scale_xbr.h

if BUILD_MSL_SHADERS
# The shaders in Metal, for macOS: made from the SPIR-V while building.
MSL_SHADERS = \
	shaders/air.frag.msl.h \
	shaders/ao.frag.msl.h \
	shaders/bloom.frag.msl.h \
	shaders/blur.frag.msl.h \
	shaders/crt.frag.msl.h \
	shaders/depth.frag.msl.h \
	shaders/glow.frag.msl.h \
	shaders/lighting.frag.msl.h \
	shaders/mask.frag.msl.h \
	shaders/tree.frag.msl.h \
	shaders/ocean.frag.msl.h \
	shaders/occlusion.frag.msl.h \
	shaders/post.frag.msl.h \
	shaders/sea_flow.frag.msl.h \
	shaders/sea_foam.frag.msl.h \
	shaders/sea_level.frag.msl.h \
	shaders/shore.frag.msl.h \
	shaders/wake.frag.msl.h \
	shaders/water.frag.msl.h

nodist_libimagewin_la_SOURCES = $(MSL_SHADERS)
BUILT_SOURCES = $(MSL_SHADERS)
CLEANFILES = $(MSL_SHADERS)
AM_CPPFLAGS += -DHAVE_MSL_SHADERS -I$(builddir)

# Compiled ahead as well, if Apple's Metal compiler is here (spv_to_msl.py).
if BUILD_METALLIB
MSL_OPTIONS = --metallib
AM_CPPFLAGS += -DHAVE_METALLIB_SHADERS
endif

shaders/%.frag.msl.h: shaders/%.frag.spv.h shaders/spv_to_msl.py
	@$(MKDIR_P) shaders
	$(PYTHON3) $(srcdir)/shaders/spv_to_msl.py $(MSL_OPTIONS) $(SPIRV_CROSS) $< $@
endif
endif
endif

EXTRA_DIST = \
	shaders/spv_to_msl.py \
	shaders/air.frag \
	shaders/ao.frag \
	shaders/bloom.frag \
	shaders/blur.frag \
	shaders/crt.frag \
	shaders/frame.glsl \
	shaders/land.glsl \
	shaders/depth.frag \
	shaders/glow.frag \
	shaders/lighting.frag \
	shaders/mask.frag \
	shaders/tree.frag \
	shaders/ocean.frag \
	shaders/occlusion.frag \
	shaders/post.frag \
	shaders/sea.glsl \
	shaders/sea_flow.frag \
	shaders/sea_foam.frag \
	shaders/sea_level.frag \
	shaders/shore.frag \
	shaders/wake.frag \
	shaders/trace.glsl \
	shaders/water.frag
