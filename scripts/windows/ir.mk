# Run after Blood has emitted its current set of Windows LLVM modules.
# Compile independently under the original make jobserver. LLD honors the
# alternate symbols that Blood's Windows runtime embeds in its COFF objects.
IR := $(BUILD)/ir
OBJECTS := $(patsubst $(IR)/%.ll,$(IR)/%.o,$(wildcard $(IR)/*.ll))

$(BUILD)/core.a: $(OBJECTS)
	@rm -f -- $@.new
	$(AR) rcs $@.new $^
	mv $@.new $@

$(IR)/%.o: $(IR)/%.ll
	$(CC) -O2 -ffp-contract=off -Wno-override-module -c $< -o $@
