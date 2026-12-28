"""param.py: makes the description of the app for the PlayStation 5 out of that of the template.

    python3 param.py TEMPLATE_PARAM_JSON FILE
"""
import json
import sys

with open(sys.argv[1]) as file:
    param = json.load(file)

param["titleId"] = "PPSA99706"
param["conceptId"] = "99706"
param["contentId"] = "UP9000-PPSA99706_00-TABLETENNIS00001"
param["contentVersion"] = "01.000.000"
param["localizedParameters"]["en-US"]["titleName"] = "Rockstar Games Presents Table Tennis"
param["attribute"] = param["attribute3"] = 0
# What OpenGL needs: room for the addresses and the page tables of the graphics chip.
param["amm"] = {"multimapVaRangeInGib": 512, "pagetableMemorySizeInMib": 256, "vaRangeInGib": 512}
param["kernel"] = {"cpuPageTableSize": 0x10000000, "gpuPageTableSize": 0x10000000}

with open(sys.argv[2], "w") as file:
    json.dump(param, file, indent=2)
