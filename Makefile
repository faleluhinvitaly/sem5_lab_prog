CXX ?= g++
CXXFLAGS = -O2 -g -Wall

all: node fuzz_cfg

node: node.cpp api.cpp api.h
	$(CXX) $(CXXFLAGS) -o node node.cpp api.cpp

fuzz_cfg: fuzz_cfg.cpp api.cpp api.h
	$(CXX) -g -O1 -fsanitize=address -o fuzz_cfg fuzz_cfg.cpp api.cpp

fuzz_cfg_vuln: fuzz_cfg.cpp api.cpp api.h
	$(CXX) -g -O1 -fsanitize=address -DVULN -o fuzz_cfg_vuln fuzz_cfg.cpp api.cpp

fuzz: fuzz_cfg fuzz_cfg_vuln
	python3 fuzz.py ./fuzz_cfg 5000
	rm -rf crashes
	python3 fuzz.py ./fuzz_cfg_vuln 5000

clean:
	rm -f node fuzz_cfg fuzz_cfg_vuln fuzz_in.ini timer-m*.csv core* && rm -rf crashes
