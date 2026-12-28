# Books addon: keep the addon's own tree ahead of the player's built-in ebook
# headers (the addon carries newer versions of the same paths). The native
# reader helper is built from the pinned sources by tools/native-reader/build.py.
books_CFLAGS = -iquote $(CURDIR)/books -include $(CURDIR)/books/src/gui/ebook/books_extra.h \
	-DBOOKS_HOST_TOOL_PATH=\"$(BUILD_DIR)/host/books-native/sonix_booktool\"

BOOKS_NATIVE_SRCS = $(CURDIR)/books/tools/native-reader/build.py \
	$(CURDIR)/books/tools/native-reader/booktool.c \
	$(CURDIR)/books/tools/native-reader/sources.json \
	$(CURDIR)/books/src/system/ebook/booktool_protocol.h

$(BUILD_DIR)/target/books-native.stamp: $(BOOKS_NATIVE_SRCS) $(CROSS_CC)
	@mkdir -p $(@D)
	python3 $(CURDIR)/books/tools/native-reader/build.py --target target \
		--work $(BUILD_DIR)/native-books --output $(CURDIR)/books/assets/bin --jobs 4
	@touch $@

$(BUILD_DIR)/host/books-native.stamp: $(BOOKS_NATIVE_SRCS)
	@mkdir -p $(@D)
	python3 $(CURDIR)/books/tools/native-reader/build.py --target host \
		--work $(BUILD_DIR)/native-books --output $(BUILD_DIR)/host/books-native --jobs 4
	@touch $@

$(BUILD_DIR)/target/books.so: | $(BUILD_DIR)/target/books-native.stamp
$(BUILD_DIR)/host/books.so: | $(BUILD_DIR)/host/books-native.stamp
