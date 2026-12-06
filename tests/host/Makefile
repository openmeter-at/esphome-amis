CXXFLAGS ?= -std=c++17 -O1 -g -Wall -Wextra -Werror
SRC = test_demand.cpp ../../components/amis/demand.cpp

.PHONY: test sanitize clean
test: test_demand
	./test_demand

test_demand: $(SRC) ../../components/amis/demand.h
	$(CXX) $(CXXFLAGS) -o $@ $(SRC)

sanitize: $(SRC)
	$(CXX) $(CXXFLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all -o test_demand_san $(SRC)
	./test_demand_san

clean:
	rm -f test_demand test_demand_san
