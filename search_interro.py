import sys
sys.path.insert(0, 'C:/Users/Komfig/Documents/Programming/c++/DetroitSDK')
from tools.qdlua.bigfile import BigFile
bf = BigFile()
for entry in bf.entries:
    if '0401' in str(entry) or 'Interrogation' in str(entry) or 'interrogation' in str(entry):
        print(entry)