#import "FSDemoSettingsViewController.h"
#import "FSDemoPictureInPicture.h"

@implementation FSDemoSettingsViewController

- (NSInteger)tableView:(UITableView *)tableView numberOfRowsInSection:(NSInteger)section
{
    return 1;
}

- (UITableViewCell *)tableView:(UITableView *)tableView cellForRowAtIndexPath:(NSIndexPath *)indexPath
{
    UITableViewCell *cell = [tableView dequeueReusableCellWithIdentifier:@"BackgroundPiP"];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:@"BackgroundPiP"];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        cell.textLabel.text = @"进入后台时开启画中画";
        cell.textLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
        cell.textLabel.adjustsFontForContentSizeCategory = YES;
        cell.textLabel.numberOfLines = 0;
        UISwitch *toggle = [[UISwitch alloc] init];
        toggle.accessibilityLabel = cell.textLabel.text;
        [toggle addTarget:self action:@selector(backgroundPiPChanged:) forControlEvents:UIControlEventValueChanged];
        cell.accessoryView = toggle;
    }
    ((UISwitch *)cell.accessoryView).on = FSDemoPictureInPicture.enabledInBackground;
    return cell;
}

- (void)backgroundPiPChanged:(UISwitch *)toggle
{
    FSDemoPictureInPicture.enabledInBackground = toggle.isOn;
}

@end
