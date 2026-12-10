# make            -> all STLs in stl/
# make stl/filla-panel-shell.stl
OPENSCAD ?= $(shell command -v openscad || echo /opt/homebrew/bin/openscad)
SRC      := filla-panel-enclosure.scad
PARTS    := bezel lightguide shell j3cover z1mount stand
STLS     := $(PARTS:%=stl/filla-panel-%.stl)

all: $(STLS)

stl/filla-panel-%.stl: $(SRC)
	@mkdir -p stl
	$(OPENSCAD) -q --hardwarnings -D 'part="$*"' -o $@ $<

clean:
	rm -f $(STLS)

.PHONY: all clean
