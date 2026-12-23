CXX ?= g++
CXXFLAGS ?= -std=c++17 -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable
SAN = -g -fsanitize=address,undefined
CORE = ../../components/ap_portal/ap_portal_core.h
ARDUINO = $(CORE) ../../components/ap_portal/ap_portal_radio.h ../../src/ApPortal.h $(wildcard stubs/*.h stubs_driver/*.h)

test: test_core test_arduino test_sketch
	./test_core
	./test_arduino
	./test_sketch

test_core: test_core.cpp $(CORE)
	$(CXX) $(CXXFLAGS) -o $@ test_core.cpp

# the Arduino layer with a pretend radio and clock (stubs/)
test_arduino: test_arduino.cpp $(ARDUINO)
	$(CXX) $(CXXFLAGS) -Istubs -o $@ test_arduino.cpp

# the sketch of the README with a pretend Wi-Fi driver and routers around it (stubs_driver/)
test_sketch: test_sketch.cpp $(ARDUINO)
	$(CXX) $(CXXFLAGS) -Istubs_driver -o $@ test_sketch.cpp

asan: test_core.cpp test_arduino.cpp test_sketch.cpp $(ARDUINO)
	$(CXX) $(CXXFLAGS) $(SAN) -o test_core_asan test_core.cpp && ./test_core_asan
	$(CXX) $(CXXFLAGS) $(SAN) -Istubs -o test_arduino_asan test_arduino.cpp && ./test_arduino_asan
	$(CXX) $(CXXFLAGS) $(SAN) -Istubs_driver -o test_sketch_asan test_sketch.cpp && ./test_sketch_asan

clean:
	rm -rf test_core test_arduino test_sketch test_core_asan test_arduino_asan test_sketch_asan *.dSYM

.PHONY: test asan clean
