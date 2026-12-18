CXX ?= g++
CXXFLAGS = -O3 -g -Wall -fno-strict-aliasing

all: node fuzz_cfg

node: node.cpp api.cpp api.h
	$(CXX) $(CXXFLAGS) -o node node.cpp api.cpp

# обёртка для фаззинга, с проверкой памяти (ASan)
fuzz_cfg: fuzz_cfg.cpp api.cpp api.h
	$(CXX) -g -O1 -fsanitize=address -o fuzz_cfg fuzz_cfg.cpp api.cpp

# то же самое, но в загрузчике оставлена ошибка с переполнением буфера
fuzz_cfg_vuln: fuzz_cfg.cpp api.cpp api.h
	$(CXX) -g -O1 -fsanitize=address -DVULN -o fuzz_cfg_vuln fuzz_cfg.cpp api.cpp

# всё для задания с фаззингом одной командой: make fuzz
fuzz: fuzz_cfg fuzz_cfg_vuln
	python3 fuzz.py ./fuzz_cfg 5000
	rm -rf crashes
	python3 fuzz.py ./fuzz_cfg_vuln 5000

# сборка PDF-версий отчёта и Программы-методики испытаний (pandoc)
pdf:
	sh build_pdf.sh PMI.md PMI.pdf
	sh build_pdf.sh REPORT.md REPORT.pdf

clean:
	rm -f node fuzz_cfg fuzz_cfg_vuln fuzz_cfg_asan fuzz_in.ini timer-m*.csv late-m*.csv hist-m*.csv report-m*.txt core* && rm -rf crashes
