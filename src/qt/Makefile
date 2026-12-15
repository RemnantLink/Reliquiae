.PHONY: FORCE
all: FORCE
	$(MAKE) -C .. reliquiae_qt test_reliquiae_qt
clean: FORCE
	$(MAKE) -C .. reliquiae_qt_clean test_reliquiae_qt_clean
check: FORCE
	$(MAKE) -C .. test_reliquiae_qt_check
reliquiae-qt reliquiae-qt.exe: FORCE
	 $(MAKE) -C .. reliquiae_qt
apk: FORCE
	$(MAKE) -C .. reliquiae_qt_apk
