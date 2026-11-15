# PC preview of the character (same code as the board). Needs the converted model in src/model_data.c.
#   make            -> ./preview
#   make gif SCENE="4 20 2:act=yawn"  -> out/scene.gif  (seconds fps events...)
SRC = ../../src
CXX ?= g++
CC  ?= gcc
CFLAGS = -O2 -Wall -Wno-unused-function -I$(SRC) -I$(SRC)/character
OBJ = preview.o render3d.o sheep_model.o model_data.o character.o clips.o

preview: $(OBJ)
	$(CXX) -o $@ $(OBJ) -lm

preview.o: preview.cpp
	$(CXX) $(CFLAGS) -c $< -o $@
render3d.o: $(SRC)/render3d.cpp $(SRC)/render3d.h $(SRC)/r3d_port.h
	$(CXX) $(CFLAGS) -c $< -o $@
sheep_model.o: $(SRC)/sheep_model.cpp $(SRC)/sheep_model.h $(SRC)/model_data.h
	$(CXX) $(CFLAGS) -c $< -o $@
model_data.o: $(SRC)/model_data.c
	$(CC) -O1 -I$(SRC) -c $< -o $@
character.o: $(SRC)/character/character.c $(SRC)/character/*.h
	$(CC) $(CFLAGS) -std=c99 -c $< -o $@
clips.o: $(SRC)/character/clips.c $(SRC)/character/*.h
	$(CC) $(CFLAGS) -std=c99 -c $< -o $@

clean:
	rm -f $(OBJ) preview
