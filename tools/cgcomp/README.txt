cgcomp di PSL1GHT (https://github.com/ps3dev/PSL1GHT, tools/cgcomp, licenza MIT: LICENSE).
Modifica di LAIKA 64 PS3: in source/compilerfp.cpp la lettura di un registro di uscita
(o[COLR] ecc.) diventa la lettura del registro temporaneo corrispondente, come fa l hardware NV40.
Compilato durante la build (serve libCg.so di NVIDIA, pacchetti nvidia-cg-toolkit).
