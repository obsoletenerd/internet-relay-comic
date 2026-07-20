CXX = clang++
CXXFLAGS = -std=c++17 -g -Wall -Wno-unused-variable -Wno-writable-strings
LDLIBS = -lz

SRCS = vector2d.cpp bbox.cpp spline.cpp avb.cpp avatar.cpp textpose.cpp balloon.cpp panel.cpp engine.cpp main.cpp
OBJS = $(SRCS:.cpp=.o)

comicengine: $(OBJS)
	$(CXX) -o $@ $(OBJS) $(LDLIBS)

%.o: %.cpp shim.h avatar.h balloon.h panel.h engine.h pe.h bbox.h vector2d.h spline.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

check: comicengine
	./comicengine ../comic-chat-main/v2.5-beta-1-modern/comicart

# The Mac app (renderer + AppKit shell in app.mm). Binary: IRComic;
# `make bundle` wraps it as "Internet Relay Comic.app".
ENGOBJS = $(filter-out main.o,$(OBJS))
FRAMEWORKS = -framework Cocoa -framework CoreText -framework ImageIO -framework Network -framework Security
ART = ../../comic-chat-main/v2.5-beta-1-modern/comicart
APPDIR = Internet Relay Comic.app

IRComic: $(ENGOBJS) render.o app.o
	$(CXX) -o $@ $(ENGOBJS) render.o app.o $(LDLIBS) $(FRAMEWORKS)

render.o: render.cpp render.h shim.h avatar.h balloon.h panel.h engine.h pe.h bbox.h vector2d.h spline.h
	$(CXX) $(CXXFLAGS) -c render.cpp -o render.o

app.o: app.mm render.h
	$(CXX) $(CXXFLAGS) -fobjc-arc -c app.mm -o app.o

app: IRComic

run: IRComic
	./IRComic $(ART)

irctest: IRComic
	./IRComic --irctest

rendercheck: IRComic
	./IRComic $(ART) --selftest strip.png

# Build "Internet Relay Comic.app": binary + Info.plist + bundled art
# (+ AppIcon.icns if present), ad-hoc signed. For distribution, re-sign with a
# Developer ID and notarize.
bundle: IRComic
	rm -rf "$(APPDIR)"
	mkdir -p "$(APPDIR)/Contents/MacOS" "$(APPDIR)/Contents/Resources/comicart"
	cp IRComic "$(APPDIR)/Contents/MacOS/"
	cp Info.plist "$(APPDIR)/Contents/"
	cp $(ART)/*.avb $(ART)/*.bgb "$(APPDIR)/Contents/Resources/comicart/"
	if [ -d AppIcon.icon ]; then \
		xcrun actool "$(CURDIR)/AppIcon.icon" --compile "$(CURDIR)/$(APPDIR)/Contents/Resources" \
			--minimum-deployment-target 11.0 --platform macosx --app-icon AppIcon \
			--output-partial-info-plist /tmp/ircomic-actool-partial.plist; \
	elif [ -f AppIcon.icns ]; then cp AppIcon.icns "$(APPDIR)/Contents/Resources/"; fi
	xattr -d com.apple.FinderInfo "$(APPDIR)" 2>/dev/null || true
	codesign --force -s - "$(APPDIR)"
	@echo "Built $(APPDIR)"

clean:
	rm -f $(OBJS) app.o comicengine IRComic ComicChat strip.png strip.png.pdf
	rm -rf "$(APPDIR)"
