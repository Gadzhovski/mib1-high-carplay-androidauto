/* Parse an esd directory with a real GEM jar (e.g. the unit backup's GEM.jar) and list the screens it loads. */
import de.audi.gem.parser.*;
import de.audi.gem.model.*;
import java.io.File;
import java.util.*;
public class GemParse {
  public static void main(String[] a) throws Exception {
    de.audi.gem.logger.LogMan.logging = true; de.audi.gem.logger.LogMan.setLogMode(0);
    ESDFileParser p = ESDFileParser.getInstance();
    int r = p.start(new File(a[0]));
    System.out.println("start() = " + r + ", screens parsed = " + p.runningScreenId + ", errors = " + ScreenParser.errorCount);
    for (int i = 0; i < p.runningScreenId; i++) System.out.println("  screen " + i + ": " + p.getScreen(i).getScreenName());
  }
}
