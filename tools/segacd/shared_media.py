"""Use the single media implementation selected by the Genesis gitlink."""
from pathlib import Path
import sys

PROVIDER = Path(__file__).resolve().parents[2] / 'external/segagenesisrecomp/tools/segacd'
if not (PROVIDER / 'owned_media.py').is_file():
    raise ImportError('Initialize the pinned Genesis submodule for the shared media provider')
sys.path.append(str(PROVIDER))
import disc_image
import owned_media
import sgcd_owned_extract
